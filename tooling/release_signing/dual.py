"""Dual LMS and ML-DSA-87 signature records.

A release artifact gets two detached signatures and one JSON record that
binds the artifact digests, both signatures, and both public key
fingerprints. Signing fails closed: the record is written only after both
signatures verify.
"""

from __future__ import annotations

import json
from datetime import datetime, timezone
from pathlib import Path
from typing import Optional

from .io_utils import sha256_bytes, sha256_file, sha384_file, write_atomic
from .lms import LmsSignature
from .mldsa import detect_backend

DUAL_VERSION = 2
LMS_PLACEHOLDER = b"LMS-PLACEHOLDER-UNVERIFIED"
MLDSA_PLACEHOLDER = b"MLDSA87-PLACEHOLDER-UNVERIFIED"


class SigningError(RuntimeError):
    """A required signing backend or key is missing."""


class PlaceholderRefused(SigningError):
    """A placeholder was requested while real signatures are required."""


class VerificationError(RuntimeError):
    """A signature failed verification."""


def _utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _lms_record(signer, signature: Optional[LmsSignature],
                verified: bool) -> dict:
    if signature is None:
        return {
            "algorithm": signer.algorithm_name() if signer else "LMS",
            "signature": LMS_PLACEHOLDER.hex(),
            "signature_bytes": len(LMS_PLACEHOLDER),
            "verified": False,
            "placeholder": True,
        }
    return {
        "algorithm": signer.algorithm_name(),
        "signature": signature.signature.hex(),
        "signature_bytes": len(signature.signature),
        "public_key_sha256": sha256_bytes(signer.public_key_bytes()),
        "lms_index": signature.index,
        "remaining": signature.remaining,
        "verified": verified,
        "placeholder": False,
    }


def _mldsa_record(backend, public_path: Optional[Path], signature: Optional[bytes],
                  verified: bool) -> dict:
    record = {
        "algorithm": "ML-DSA-87",
        "implementation": backend.implementation if backend else "none",
        "signature": (signature or MLDSA_PLACEHOLDER).hex(),
        "signature_bytes": len(signature or MLDSA_PLACEHOLDER),
        "verified": verified,
        "placeholder": signature is None,
    }
    if public_path and public_path.exists():
        record["public_key_sha256"] = sha256_bytes(public_path.read_bytes())
    return record


def sign_artifact(artifact_path: Path, out_dir: Path,
                  lms_signer=None, mldsa_backend=None,
                  mldsa_private_path: Optional[Path] = None,
                  mldsa_public_path: Optional[Path] = None,
                  allow_placeholder: bool = False,
                  require_real: bool = False,
                  artifact_type: Optional[str] = None) -> dict:
    """Sign one artifact with both legs and write the v2 record."""
    artifact_path = Path(artifact_path)
    out_dir = Path(out_dir)
    if not artifact_path.exists():
        raise SigningError(f"artifact not found: {artifact_path}")

    lms_missing = lms_signer is None
    mldsa_missing = (
        mldsa_backend is None
        or mldsa_private_path is None
        or mldsa_public_path is None
        or not Path(mldsa_private_path).exists()
        or not Path(mldsa_public_path).exists()
    )
    if (lms_missing or mldsa_missing):
        if require_real:
            raise PlaceholderRefused(
                "real signatures are required but a backend or key is missing"
            )
        if not allow_placeholder:
            missing = []
            if lms_missing:
                missing.append("LMS")
            if mldsa_missing:
                missing.append("ML-DSA-87")
            raise SigningError(
                "missing signing material for: " + ", ".join(missing)
                + "; pass --allow-placeholder only for non-release builds"
            )

    lms_signature = None if lms_missing else lms_signer.sign(artifact_path.read_bytes())
    mldsa_signature = None if mldsa_missing else mldsa_backend.sign_file(
        Path(mldsa_private_path), artifact_path
    )

    lms_verified = False
    if lms_signature is not None:
        lms_verified = lms_signer.verify(
            artifact_path.read_bytes(), lms_signature.signature
        )
    mldsa_verified = False
    if mldsa_signature is not None:
        mldsa_verified = mldsa_backend.verify_file(
            Path(mldsa_public_path), artifact_path, mldsa_signature
        )

    if not lms_missing and not lms_verified:
        raise VerificationError("LMS signature failed verification")
    if not mldsa_missing and not mldsa_verified:
        raise VerificationError("ML-DSA-87 signature failed verification")

    lms_record = _lms_record(
        lms_signer, lms_signature, lms_verified
    )
    mldsa_record = _mldsa_record(
        mldsa_backend, mldsa_public_path, mldsa_signature, mldsa_verified
    )
    placeholders = []
    if lms_record["placeholder"]:
        placeholders.append("lms")
    if mldsa_record["placeholder"]:
        placeholders.append("mldsa87")

    dual = {
        "version": DUAL_VERSION,
        "artifact": artifact_path.name,
        "artifact_size": artifact_path.stat().st_size,
        "sha256": sha256_file(artifact_path),
        "sha384": sha384_file(artifact_path),
        "created_utc": _utc_now(),
        "lms": lms_record,
        "mldsa87": mldsa_record,
        # Legacy top-level fields keep verify_release.py v1 readers working.
        "lms_signature": lms_record["signature"],
        "mldsa87_signature": mldsa_record["signature"],
        "dual_signed": lms_verified and mldsa_verified,
        "real_signatures": not placeholders,
        "placeholder_legs": placeholders,
    }
    if artifact_type:
        dual["artifact_type"] = artifact_type

    out_dir.mkdir(parents=True, exist_ok=True)
    write_atomic(
        out_dir / f"{artifact_path.name}.lms.sig",
        bytes.fromhex(lms_record["signature"]),
        mode=0o644,
    )
    write_atomic(
        out_dir / f"{artifact_path.name}.mldsa.sig",
        bytes.fromhex(mldsa_record["signature"]),
        mode=0o644,
    )
    write_atomic(
        out_dir / f"{artifact_path.name}.dual.json",
        (json.dumps(dual, indent=2) + "\n").encode("utf-8"),
        mode=0o644,
    )
    return dual


def load_dual(path: Path) -> dict:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def verify_artifact(artifact_path: Path, dual_path: Path,
                    lms_public_path: Optional[Path] = None,
                    mldsa_public_path: Optional[Path] = None,
                    mldsa_backend=None) -> dict:
    """Verify a v1 or v2 dual record using public keys only."""
    artifact_path = Path(artifact_path)
    dual = load_dual(dual_path)
    version = int(dual.get("version", 1))
    lms_record = dual.get("lms", {})
    mldsa_record = dual.get("mldsa87", {})

    lms_hex = lms_record.get("signature") or dual.get("lms_signature", "")
    mldsa_hex = mldsa_record.get("signature") or dual.get("mldsa87_signature", "")
    lms_signature = bytes.fromhex(lms_hex) if lms_hex else b""
    mldsa_signature = bytes.fromhex(mldsa_hex) if mldsa_hex else b""

    size_ok = artifact_path.stat().st_size == dual.get("artifact_size")
    sha256_ok = sha256_file(artifact_path) == dual.get("sha256")
    sha384_ok = sha384_file(artifact_path) == dual.get("sha384")

    lms_ok = False
    lms_reason = "missing public key"
    if lms_public_path and lms_signature and lms_signature != LMS_PLACEHOLDER:
        try:
            import pyhsslms  # type: ignore
            public_key = pyhsslms.HssLmsPublicKey(str(lms_public_path))
            lms_ok = bool(public_key.verify(artifact_path.read_bytes(), lms_signature))
            lms_reason = "ok" if lms_ok else "signature rejected"
        except Exception as error:
            lms_reason = f"verification error: {error}"
    elif lms_signature == LMS_PLACEHOLDER:
        lms_reason = "placeholder"

    mldsa_ok = False
    mldsa_reason = "missing public key or backend"
    if mldsa_signature == MLDSA_PLACEHOLDER:
        mldsa_reason = "placeholder"
    elif mldsa_public_path:
        backend = mldsa_backend or detect_backend()
        if backend is None:
            mldsa_reason = "no ML-DSA-87 backend"
        elif not mldsa_signature:
            mldsa_reason = "missing signature"
        else:
            try:
                mldsa_ok = backend.verify_file(
                    Path(mldsa_public_path), artifact_path, mldsa_signature
                )
                mldsa_reason = "ok" if mldsa_ok else "signature rejected"
            except Exception as error:
                mldsa_reason = f"verification error: {error}"

    fingerprint_ok = True
    if lms_public_path and lms_record.get("public_key_sha256"):
        fingerprint_ok &= (
            sha256_bytes(Path(lms_public_path).read_bytes())
            == lms_record["public_key_sha256"]
        )
    if mldsa_public_path and mldsa_record.get("public_key_sha256"):
        fingerprint_ok &= (
            sha256_bytes(Path(mldsa_public_path).read_bytes())
            == mldsa_record["public_key_sha256"]
        )

    placeholders = []
    if lms_signature == LMS_PLACEHOLDER:
        placeholders.append("lms")
    if mldsa_signature == MLDSA_PLACEHOLDER:
        placeholders.append("mldsa87")

    return {
        "artifact": artifact_path.name,
        "version": version,
        "size_ok": size_ok,
        "sha256_ok": sha256_ok,
        "sha384_ok": sha384_ok,
        "fingerprint_ok": fingerprint_ok,
        "lms_verified": lms_ok,
        "lms_reason": lms_reason,
        "mldsa87_verified": mldsa_ok,
        "mldsa87_reason": mldsa_reason,
        "placeholder_legs": placeholders,
        "dual_valid": bool(
            size_ok and sha256_ok and sha384_ok and fingerprint_ok
            and lms_ok and mldsa_ok and not placeholders
        ),
    }
