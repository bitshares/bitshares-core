"""LMS release signer with a sealed one-time-index ledger.

pyhsslms implements RFC 8554 and SP 800-208. It stores the HSS one-time
index inside the ``.prv`` file and rewrites that file on every signature.
This module treats that file as authoritative and adds a sealed ledger
that records the highest reserved index. The ledger catches a restored
``.prv`` that would otherwise reuse an index.

The reservation protocol is in the design spec, section 6. The short
version: reserve the next index in the ledger before signing, seal the
advanced key after signing, then mark the reservation as signed. A crash
at any point burns an index and never reuses one.

DEVIATION (AD-9-149): LMS key state is not held inside a hardware HSM token.
The LMS private key is generated in a plaintext temporary directory
(/dev/shm when available, else tempfile.gettempdir()), then sealed to disk
with an HSM-held wrapping key. The index ledger is likewise a sealed file on
disk. This sealed-file model is a documented deviation from the
"key generated and state held inside PKCS#11 token" requirement. Migration
to true HSM-state (generate key inside the token, sign inside the token) is
postponed to a hardware-HSM procurement cycle.
"""

from __future__ import annotations

import contextlib
import fcntl
import hashlib
import json
import os
import shutil
import tempfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Optional

from .io_utils import write_atomic as _write_atomic

try:
    import pyhsslms  # type: ignore
    HAS_PYHSSLMS = True
except ImportError:
    pyhsslms = None  # type: ignore
    HAS_PYHSSLMS = False


DEFAULT_PARAMS = "h10"
PARAM_CHOICES = ("h5", "h10", "h15")
BURN_LIMIT = 4
LEDGER_VERSION = 1


class LmsError(RuntimeError):
    """LMS backend failure."""


class LmsStateError(LmsError):
    """The key and ledger disagree in a way that requires a human."""


class LmsBusyError(LmsError):
    """Another process holds the signing lock."""


class LmsExhaustedError(LmsError):
    """The key has no signatures left."""


@dataclass(frozen=True)
class LmsSignature:
    signature: bytes
    index: int
    remaining: int


def _utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _private_tempdir() -> Path:
    """Generate a temp directory for the LMS key.

    DEVIATION (AD-9-149): The LMS private key is materialized in plaintext
    here before being sealed to disk. A true HSM-backed implementation would
    generate the key inside the PKCS#11 token and never expose plaintext.
    See module docstring for the full deviation note.
    """
    candidates = ["/dev/shm", tempfile.gettempdir()]
    for candidate in candidates:
        if os.path.isdir(candidate) and os.access(candidate, os.W_OK):
            directory = Path(tempfile.mkdtemp(prefix="bts-lms-", dir=candidate))
            os.chmod(directory, 0o700)
            return directory
    raise LmsError("no writable temporary directory")


def _wipe_directory(directory: Path) -> None:
    """Best-effort overwrite and removal of a temporary key directory."""
    if not directory.exists():
        return
    for entry in directory.iterdir():
        if entry.is_file():
            try:
                size = entry.stat().st_size
                with open(entry, "r+b") as handle:
                    handle.write(b"\x00" * size)
                    handle.flush()
                    os.fsync(handle.fileno())
            except OSError:
                pass
            try:
                entry.unlink()
            except OSError:
                pass
    try:
        directory.rmdir()
    except OSError:
        shutil.rmtree(directory, ignore_errors=True)


class LmsSigner:
    """A sealed LMS/HSS private key and its reservation ledger."""

    def __init__(self, base_path: Path, vault, params: str,
                 max_signatures: int, fingerprint: str):
        self.base_path = Path(base_path)
        self.vault = vault
        self.params = params
        self.max_signatures = max_signatures
        self.fingerprint = fingerprint
        self.public_path = self.base_path.with_suffix(".pub")
        self.private_blob_path = Path(str(self.base_path) + ".prv.enc")
        self.ledger_blob_path = Path(str(self.base_path) + ".ledger.enc")
        self.metadata_path = self.base_path.with_suffix(".json")
        self.lock_path = Path(str(self.base_path) + ".lock")

    # -- names ---------------------------------------------------------

    def _object_name(self, suffix: str) -> str:
        return f"{self.base_path.name}:{self.fingerprint[:16]}:{suffix}"

    def algorithm_name(self) -> str:
        return f"LMS_SHA256_M32_{self.params.upper()}/LMOTS_SHA256_N32_W8"

    # -- creation ------------------------------------------------------

    @classmethod
    def generate(cls, base_path: Path, vault, params: str = DEFAULT_PARAMS):
        if not HAS_PYHSSLMS:
            raise LmsError("pyhsslms is not installed")
        if params not in PARAM_CHOICES:
            raise LmsError(f"unknown LMS parameter set {params!r}")
        base_path = Path(base_path)
        base_path.parent.mkdir(parents=True, exist_ok=True)
        lms_type = getattr(pyhsslms, f"lms_sha256_m32_{params}")
        lmots_type = getattr(pyhsslms, "lmots_sha256_n32_w8")

        temporary = _private_tempdir()
        try:
            key_base = temporary / "key"
            private_key = pyhsslms.HssLmsPrivateKey.genkey(
                str(key_base), levels=1,
                lms_type=lms_type, lmots_type=lmots_type,
            )
            max_signatures = private_key.hss_prv.maxSignatures()
            private_bytes = (temporary / "key.prv").read_bytes()
            public_bytes = (temporary / "key.pub").read_bytes()
            fingerprint = hashlib.sha256(public_bytes).hexdigest()
            signer = cls(base_path, vault, params, max_signatures, fingerprint)

            _write_atomic(signer.public_path, public_bytes, mode=0o644)
            _write_atomic(
                signer.private_blob_path,
                vault.seal(signer._object_name("prv"), private_bytes),
            )
            ledger = {
                "version": LEDGER_VERSION,
                "used": 0,
                "status": "signed",
                "max": max_signatures,
                "key_fingerprint": fingerprint,
            }
            signer._write_ledger(ledger)
            signer.metadata_path.write_text(json.dumps({
                "algorithm": signer.algorithm_name(),
                "params": params,
                "max_signatures": max_signatures,
                "key_fingerprint": fingerprint,
                "created_utc": _utc_now(),
            }, indent=2) + "\n", encoding="utf-8")
            return signer
        finally:
            _wipe_directory(temporary)

    @classmethod
    def load(cls, base_path: Path, vault) -> "LmsSigner":
        if not HAS_PYHSSLMS:
            raise LmsError("pyhsslms is not installed")
        base_path = Path(base_path)
        public_path = base_path.with_suffix(".pub")
        private_blob_path = Path(str(base_path) + ".prv.enc")
        ledger_blob_path = Path(str(base_path) + ".ledger.enc")
        metadata_path = base_path.with_suffix(".json")
        for path in (public_path, private_blob_path, ledger_blob_path):
            if not path.exists():
                raise LmsError(f"missing LMS key file: {path}")
        public_bytes = public_path.read_bytes()
        fingerprint = hashlib.sha256(public_bytes).hexdigest()
        metadata = {}
        if metadata_path.exists():
            metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
        params = metadata.get("params", DEFAULT_PARAMS)
        signer = cls(
            base_path, vault, params,
            int(metadata.get("max_signatures", 0)), fingerprint,
        )
        ledger = signer._read_ledger()
        if not signer.max_signatures:
            signer.max_signatures = int(ledger["max"])
        return signer

    @classmethod
    def import_legacy(cls, base_path: Path, vault) -> "LmsSigner":
        """Seal an existing plaintext ``.prv`` into the vault.

        The plaintext file is left in place so an operator can verify the
        migration. Delete it after the sealed key signs successfully.
        """
        if not HAS_PYHSSLMS:
            raise LmsError("pyhsslms is not installed")
        base_path = Path(base_path)
        private_path = base_path.with_suffix(".prv")
        public_path = base_path.with_suffix(".pub")
        if not private_path.exists() or not public_path.exists():
            raise LmsError(f"legacy LMS key not found at {base_path}")
        private_key = pyhsslms.HssLmsPrivateKey(str(base_path))
        max_signatures = private_key.hss_prv.maxSignatures()
        used = max_signatures - private_key.hss_prv.remaining()
        public_bytes = public_path.read_bytes()
        fingerprint = hashlib.sha256(public_bytes).hexdigest()
        signer = cls(base_path, vault, DEFAULT_PARAMS, max_signatures, fingerprint)
        _write_atomic(
            signer.private_blob_path,
            vault.seal(signer._object_name("prv"), private_path.read_bytes()),
        )
        signer._write_ledger({
            "version": LEDGER_VERSION,
            "used": used,
            "status": "signed",
            "max": max_signatures,
            "key_fingerprint": fingerprint,
        })
        signer.metadata_path.write_text(json.dumps({
            "algorithm": signer.algorithm_name(),
            "params": DEFAULT_PARAMS,
            "max_signatures": max_signatures,
            "key_fingerprint": fingerprint,
            "imported_utc": _utc_now(),
        }, indent=2) + "\n", encoding="utf-8")
        return signer

    # -- ledger --------------------------------------------------------

    def _read_ledger(self) -> dict:
        blob = self.ledger_blob_path.read_bytes()
        payload = self.vault.unseal(self._object_name("ledger"), blob)
        ledger = json.loads(payload.decode("utf-8"))
        if ledger.get("version") != LEDGER_VERSION:
            raise LmsStateError("unsupported ledger version")
        if ledger.get("key_fingerprint") != self.fingerprint:
            raise LmsStateError("ledger fingerprint does not match the public key")
        if int(ledger.get("max", 0)) <= 0:
            raise LmsStateError("ledger has an invalid signature limit")
        return ledger

    def _write_ledger(self, ledger: dict) -> None:
        payload = json.dumps(ledger, sort_keys=True).encode("utf-8")
        blob = self.vault.seal(self._object_name("ledger"), payload)
        _write_atomic(self.ledger_blob_path, blob)

    # -- locking -------------------------------------------------------

    @contextlib.contextmanager
    def _lock(self):
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        descriptor = os.open(self.lock_path, os.O_CREAT | os.O_RDWR, 0o600)
        try:
            try:
                fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as error:
                raise LmsBusyError(
                    f"another process holds {self.lock_path}"
                ) from error
            yield
        finally:
            try:
                fcntl.flock(descriptor, fcntl.LOCK_UN)
            finally:
                os.close(descriptor)

    # -- signing -------------------------------------------------------

    def sign(self, data: bytes) -> LmsSignature:
        with self._lock():
            ledger = self._read_ledger()
            temporary = _private_tempdir()
            try:
                key_base = temporary / "key"
                private_bytes = self.vault.unseal(
                    self._object_name("prv"), self.private_blob_path.read_bytes()
                )
                _write_atomic(temporary / "key.prv", private_bytes)
                _write_atomic(
                    temporary / "key.pub", self.public_path.read_bytes(), mode=0o644
                )
                private_key = pyhsslms.HssLmsPrivateKey(str(key_base))
                max_signatures = private_key.hss_prv.maxSignatures()
                if int(ledger["max"]) != max_signatures:
                    raise LmsStateError(
                        "ledger signature limit does not match the key"
                    )
                self.max_signatures = max_signatures
                used_key = max_signatures - private_key.hss_prv.remaining()
                used_ledger = int(ledger["used"])

                if used_key < used_ledger:
                    gap = used_ledger - used_key
                    if gap > BURN_LIMIT:
                        raise LmsStateError(
                            f"LMS rollback detected: ledger at {used_ledger}, "
                            f"key at {used_key}. Refusing to sign."
                        )
                    # Burn the reserved indices. A crash between reservation
                    # and key update leaves this gap. Burning is safe because
                    # the discarded signatures are never released.
                    for _ in range(gap):
                        private_key.sign(os.urandom(32))
                    used_key = used_ledger
                elif used_key > used_ledger:
                    # A previous run advanced the key but not the ledger.
                    used_ledger = used_key

                if used_key >= max_signatures:
                    raise LmsExhaustedError(
                        f"LMS key exhausted at {max_signatures} signatures"
                    )

                ledger.update({
                    "used": used_key + 1,
                    "status": "reserved",
                    "max": max_signatures,
                    "key_fingerprint": self.fingerprint,
                })
                self._write_ledger(ledger)

                signature = private_key.sign(data)
                advanced_private = (temporary / "key.prv").read_bytes()
                _write_atomic(
                    self.private_blob_path,
                    self.vault.seal(self._object_name("prv"), advanced_private),
                )

                ledger.update({"used": used_key + 1, "status": "signed"})
                self._write_ledger(ledger)

                if not self.verify(data, signature):
                    raise LmsStateError("LMS signature failed verification")

                return LmsSignature(
                    signature=signature,
                    index=used_key + 1,
                    remaining=max_signatures - used_key - 1,
                )
            finally:
                _wipe_directory(temporary)

    # -- inspection ----------------------------------------------------

    def public_key_bytes(self) -> bytes:
        return self.public_path.read_bytes()

    def verify(self, data: bytes, signature: bytes) -> bool:
        try:
            public_key = pyhsslms.HssLmsPublicKey(str(self.public_path))
            return bool(public_key.verify(data, signature))
        except Exception:
            return False

    def remaining(self) -> int:
        ledger = self._read_ledger()
        return int(ledger["max"]) - int(ledger["used"])

    def used(self) -> int:
        return int(self._read_ledger()["used"])

    def describe(self) -> dict:
        ledger = self._read_ledger()
        return {
            "algorithm": self.algorithm_name(),
            "params": self.params,
            "max_signatures": int(ledger["max"]),
            "used": int(ledger["used"]),
            "remaining": int(ledger["max"]) - int(ledger["used"]),
            "status": ledger["status"],
            "key_fingerprint": self.fingerprint,
            "public_key": str(self.public_path),
        }
