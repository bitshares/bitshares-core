"""ML-DSA-87 signing backends.

OpenSSL 3.5 implements ML-DSA natively, so it is the primary backend. The
liboqs-python binding is a fallback for hosts with an older OpenSSL. Both
backends expose the same small interface so the release pipeline does not
care which one produced the signature.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from pathlib import Path
from typing import Optional

MLDSA87_SIGNATURE_BYTES = 4627
MLDSA87_PUBLIC_KEY_BYTES = 2592


class MlDsaError(RuntimeError):
    """ML-DSA-87 backend failure."""


def _run(command: list[str], timeout: int = 120) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            command, check=False, capture_output=True, timeout=timeout
        )
    except FileNotFoundError as error:
        raise MlDsaError(f"command not found: {command[0]}") from error
    except subprocess.TimeoutExpired as error:
        raise MlDsaError(f"command timed out: {' '.join(command)}") from error


def _write_private(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(descriptor, "wb") as handle:
        handle.write(data)
        handle.flush()
        os.fsync(handle.fileno())


class OpenSslMlDsa87:
    """ML-DSA-87 through the OpenSSL 3.5 command line."""

    name = "openssl"

    def __init__(self, binary: Optional[str] = None):
        self.binary = binary or os.environ.get("OPENSSL_BIN") or shutil.which("openssl")
        if not self.binary:
            raise MlDsaError("openssl binary not found")
        self.version = self._read_version()
        if not self.available():
            raise MlDsaError(
                f"{self.binary} {self.version} does not report ML-DSA-87; "
                "OpenSSL 3.5 or newer is required"
            )

    def _read_version(self) -> str:
        result = _run([self.binary, "version"])
        if result.returncode != 0:
            raise MlDsaError(result.stderr.decode("utf-8", "replace").strip())
        text = result.stdout.decode("utf-8", "replace").strip()
        parts = text.split()
        return parts[1] if len(parts) > 1 else text

    def available(self) -> bool:
        result = _run([self.binary, "list", "-signature-algorithms"])
        if result.returncode != 0:
            return False
        output = result.stdout.decode("utf-8", "replace")
        return "ML-DSA-87" in output

    @property
    def implementation(self) -> str:
        return f"openssl-{self.version}"

    def generate(self, private_path: Path, public_path: Path) -> None:
        private_path.parent.mkdir(parents=True, exist_ok=True)
        result = _run([
            self.binary, "genpkey", "-algorithm", "ML-DSA-87",
            "-out", str(private_path),
        ])
        if result.returncode != 0:
            raise MlDsaError(
                "key generation failed: "
                + result.stderr.decode("utf-8", "replace").strip()
            )
        os.chmod(private_path, 0o600)
        result = _run([
            self.binary, "pkey", "-in", str(private_path),
            "-pubout", "-out", str(public_path),
        ])
        if result.returncode != 0:
            raise MlDsaError(
                "public key extraction failed: "
                + result.stderr.decode("utf-8", "replace").strip()
            )

    def sign_file(self, private_path: Path, data_path: Path) -> bytes:
        with tempfile.TemporaryDirectory(prefix="mldsa-sig-") as directory:
            signature_path = Path(directory) / "signature.bin"
            result = _run([
                self.binary, "pkeyutl", "-sign",
                "-inkey", str(private_path), "-rawin",
                "-in", str(data_path), "-out", str(signature_path),
            ])
            if result.returncode != 0:
                raise MlDsaError(
                    "signing failed: "
                    + result.stderr.decode("utf-8", "replace").strip()
                )
            signature = signature_path.read_bytes()
        if len(signature) != MLDSA87_SIGNATURE_BYTES:
            raise MlDsaError(
                f"ML-DSA-87 signature is {len(signature)} bytes, "
                f"expected {MLDSA87_SIGNATURE_BYTES}"
            )
        return signature

    def verify_file(self, public_path: Path, data_path: Path,
                    signature: bytes) -> bool:
        with tempfile.TemporaryDirectory(prefix="mldsa-verify-") as directory:
            signature_path = Path(directory) / "signature.bin"
            _write_private(signature_path, signature)
            result = _run([
                self.binary, "pkeyutl", "-verify", "-pubin",
                "-inkey", str(public_path), "-rawin",
                "-in", str(data_path), "-sigfile", str(signature_path),
            ])
        return result.returncode == 0

    def public_key_bytes(self, public_path: Path) -> bytes:
        return public_path.read_bytes()

    def describe(self) -> dict:
        return {
            "backend": "openssl",
            "implementation": self.implementation,
            "signature_bytes": MLDSA87_SIGNATURE_BYTES,
        }


class LibOqsMlDsa87:
    """ML-DSA-87 through liboqs-python."""

    name = "liboqs"

    def __init__(self):
        try:
            import oqs  # type: ignore
        except ImportError as error:
            raise MlDsaError("liboqs-python is not installed") from error
        self._oqs = oqs

    def available(self) -> bool:
        try:
            self._oqs.Signature("ML-DSA-87")
            return True
        except Exception:
            return False

    @property
    def implementation(self) -> str:
        return "liboqs-python"

    def generate(self, private_path: Path, public_path: Path) -> None:
        signer = self._oqs.Signature("ML-DSA-87")
        public_key = signer.generate_keypair()
        _write_private(private_path, signer.export_secret_key())
        _write_private(public_path, public_key)

    def sign_file(self, private_path: Path, data_path: Path) -> bytes:
        signer = self._oqs.Signature("ML-DSA-87", private_path.read_bytes())
        signature = signer.sign(data_path.read_bytes())
        if len(signature) != MLDSA87_SIGNATURE_BYTES:
            raise MlDsaError(
                f"ML-DSA-87 signature is {len(signature)} bytes, "
                f"expected {MLDSA87_SIGNATURE_BYTES}"
            )
        return signature

    def verify_file(self, public_path: Path, data_path: Path,
                    signature: bytes) -> bool:
        try:
            verifier = self._oqs.Signature("ML-DSA-87")
            return bool(verifier.verify(
                data_path.read_bytes(), signature, public_path.read_bytes()
            ))
        except Exception:
            return False

    def public_key_bytes(self, public_path: Path) -> bytes:
        return public_path.read_bytes()

    def describe(self) -> dict:
        return {
            "backend": "liboqs",
            "implementation": self.implementation,
            "signature_bytes": MLDSA87_SIGNATURE_BYTES,
        }


def detect_backend(prefer: Optional[str] = None) -> Optional[object]:
    """Return the first working backend, or None.

    ``prefer`` is ``openssl`` or ``liboqs``. OpenSSL is preferred by
    default because it ships with the platform and implements FIPS 204.
    """
    order = ["openssl", "liboqs"]
    if prefer == "liboqs":
        order = ["liboqs", "openssl"]
    for name in order:
        try:
            if name == "openssl":
                backend = OpenSslMlDsa87()
            else:
                backend = LibOqsMlDsa87()
            if backend.available():
                return backend
        except MlDsaError:
            continue
    return None
