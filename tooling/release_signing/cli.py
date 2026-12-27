"""Command line interface for dual LMS and ML-DSA-87 release signing."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from types import SimpleNamespace
from typing import Optional, Sequence

from .dual import (
    PlaceholderRefused,
    SigningError,
    VerificationError,
    sign_artifact,
    verify_artifact,
)
from .gitian import generate_gitian_descriptor
from .io_utils import sha256_bytes, write_atomic
from .lms import (
    DEFAULT_PARAMS,
    PARAM_CHOICES,
    LmsBusyError,
    LmsError,
    LmsExhaustedError,
    LmsSigner,
    LmsStateError,
    _private_tempdir,
    _wipe_directory,
)
from .mldsa import MlDsaError, detect_backend
from .vault import (
    VaultError,
    VaultIntegrityError,
    open_vault,
    read_pin,
)


def _add_vault_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--vault", choices=("softhsm", "none"), default="softhsm",
                        help="Key vault backend (default: softhsm)")
    parser.add_argument("--hsm-module", default=None,
                        help="PKCS#11 module path")
    parser.add_argument("--hsm-token", default=None,
                        help="PKCS#11 token label")
    parser.add_argument("--hsm-pin-file", default=None,
                        help="File containing the token PIN")
    parser.add_argument("--allow-plaintext-keys", action="store_true",
                        help="Allow the unencrypted vault and legacy plaintext keys")


def _add_key_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--lms-key", required=True,
                        help="LMS key base path without a suffix")
    parser.add_argument("--mldsa-key", required=True,
                        help="ML-DSA-87 key base path without a suffix")
    parser.add_argument("--mldsa-backend", choices=("openssl", "liboqs"),
                        default=None, help="Preferred ML-DSA-87 backend")


def _open_vault(args):
    pin = read_pin(args.hsm_pin_file) if args.vault == "softhsm" else None
    return open_vault(
        args.vault,
        module_path=args.hsm_module,
        token_label=args.hsm_token,
        pin=pin,
        allow_plaintext=args.allow_plaintext_keys,
    )


def _load_lms(args, vault) -> LmsSigner:
    base = Path(args.lms_key)
    sealed = Path(str(base) + ".prv.enc")
    if sealed.exists():
        return LmsSigner.load(base, vault)
    if Path(str(base) + ".prv").exists():
        if not args.allow_plaintext_keys:
            raise LmsError(
                f"found a plaintext LMS key at {base}.prv; pass "
                "--allow-plaintext-keys to seal it into the vault"
            )
        return LmsSigner.import_legacy(base, vault)
    raise LmsError(f"LMS key not found: {sealed}")


def _mldsa_paths(base: Path) -> tuple[Path, Path]:
    sealed = Path(str(base) + ".key.enc")
    public = base.with_suffix(".pub")
    if not public.exists():
        legacy = Path(str(base) + ".pub")
        if legacy.exists():
            public = legacy
    return sealed, public


def _generate_mldsa(args, vault, backend) -> dict:
    base = Path(args.mldsa_key)
    sealed, public = _mldsa_paths(base)
    temporary = _private_tempdir()
    try:
        private_path = temporary / "mldsa-private.pem"
        public_path = temporary / "mldsa-public.pem"
        backend.generate(private_path, public_path)
        public_bytes = public_path.read_bytes()
        fingerprint = sha256_bytes(public_bytes)
        object_name = f"{base.name}:{fingerprint[:16]}:mldsa-key"
        write_atomic(sealed, vault.seal(object_name, private_path.read_bytes()))
        write_atomic(public, public_bytes, mode=0o644)
        metadata = {
            "algorithm": "ML-DSA-87",
            "implementation": backend.implementation,
            "public_key_sha256": fingerprint,
            "created_utc": _utc_now(),
        }
        write_atomic(
            base.with_suffix(".json"),
            (json.dumps(metadata, indent=2) + "\n").encode("utf-8"),
            mode=0o644,
        )
        return {
            "algorithm": "ML-DSA-87",
            "implementation": backend.implementation,
            "public_key": str(public),
            "public_key_sha256": fingerprint,
        }
    finally:
        _wipe_directory(temporary)


def _materialize_mldsa(args, vault, backend, temporary: Path) -> tuple[Path, Path]:
    base = Path(args.mldsa_key)
    sealed, public = _mldsa_paths(base)
    if sealed.exists():
        if not public.exists():
            raise MlDsaError(f"public key not found: {public}")
        fingerprint = sha256_bytes(public.read_bytes())
        object_name = f"{base.name}:{fingerprint[:16]}:mldsa-key"
        private_bytes = vault.unseal(object_name, sealed.read_bytes())
        private_path = temporary / "mldsa-private.pem"
        write_atomic(private_path, private_bytes, mode=0o600)
        return private_path, public
    if base.exists():
        if not args.allow_plaintext_keys:
            raise MlDsaError(
                f"found a plaintext ML-DSA key at {base}; pass "
                "--allow-plaintext-keys to use it"
            )
        if not public.exists():
            raise MlDsaError(f"public key not found: {public}")
        return base, public
    raise MlDsaError(f"ML-DSA-87 key not found: {sealed}")


def _utc_now() -> str:
    from datetime import datetime, timezone
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _run_keygen(args) -> int:
    backend = detect_backend(prefer=args.mldsa_backend)
    if backend is None:
        raise MlDsaError("no ML-DSA-87 backend available")
    with _open_vault(args) as vault:
        lms = LmsSigner.generate(Path(args.lms_key), vault, args.lms_params)
        mldsa = _generate_mldsa(args, vault, backend)
        manifest = {
            "created_utc": _utc_now(),
            "vault": vault.describe(),
            "lms": lms.describe(),
            "mldsa87": mldsa,
        }
        out_dir = Path(args.out_dir)
        write_atomic(
            out_dir / "release-keys.json",
            (json.dumps(manifest, indent=2) + "\n").encode("utf-8"),
            mode=0o644,
        )
    print(json.dumps(manifest, indent=2))
    return 0


def _run_sign(args) -> int:
    artifacts = args.artifact or []
    manifests = args.docker_manifest or []
    if not artifacts and not manifests:
        raise SigningError("no artifacts or docker manifests supplied")
    backend = detect_backend(prefer=args.mldsa_backend)
    if backend is None and not args.allow_placeholder:
        raise MlDsaError(
            "no ML-DSA-87 backend; install OpenSSL 3.5 or liboqs-python, "
            "or pass --allow-placeholder"
        )
    with _open_vault(args) as vault:
        lms = None
        if Path(str(Path(args.lms_key)) + ".prv.enc").exists() or \
                Path(str(Path(args.lms_key)) + ".prv").exists():
            lms = _load_lms(args, vault)
        elif not args.allow_placeholder:
            raise LmsError(f"LMS key not found: {args.lms_key}")
        temporary = _private_tempdir()
        try:
            private_path = public_path = None
            if backend is not None:
                try:
                    private_path, public_path = _materialize_mldsa(
                        args, vault, backend, temporary
                    )
                except MlDsaError:
                    if not args.allow_placeholder:
                        raise
                    backend = None
            results = []
            for path in artifacts:
                results.append(sign_artifact(
                    Path(path), Path(args.out_dir),
                    lms_signer=lms, mldsa_backend=backend,
                    mldsa_private_path=private_path,
                    mldsa_public_path=public_path,
                    allow_placeholder=args.allow_placeholder,
                    require_real=args.require_real,
                ))
            for path in manifests:
                results.append(sign_artifact(
                    Path(path), Path(args.out_dir),
                    lms_signer=lms, mldsa_backend=backend,
                    mldsa_private_path=private_path,
                    mldsa_public_path=public_path,
                    allow_placeholder=args.allow_placeholder,
                    require_real=args.require_real,
                    artifact_type="docker_manifest",
                ))
        finally:
            _wipe_directory(temporary)
    print(json.dumps(results, indent=2))
    return 0


def _resolve_public(args, kind: str) -> Optional[Path]:
    explicit = args.lms_pub if kind == "lms" else args.mldsa_pub
    if explicit:
        return Path(explicit)
    key = args.lms_key if kind == "lms" else args.mldsa_key
    if not key:
        return None
    base = Path(key)
    if kind == "lms":
        candidate = base.with_suffix(".pub")
        return candidate if candidate.exists() else None
    _, public = _mldsa_paths(base)
    return public if public.exists() else None


def _run_verify(args) -> int:
    lms_public = _resolve_public(args, "lms")
    mldsa_public = _resolve_public(args, "mldsa")
    pairs = []
    if args.artifacts_dir:
        directory = Path(args.artifacts_dir)
        artifact_root = (
            Path(args.artifact_dir) if args.artifact_dir else directory
        )
        for dual_path in sorted(directory.glob("*.dual.json")):
            artifact = artifact_root / dual_path.name[: -len(".dual.json")]
            pairs.append((artifact, dual_path))
    else:
        artifacts = args.artifact or []
        duals = args.dual or []
        if len(artifacts) != len(duals):
            raise VerificationError(
                "--artifact and --dual must be supplied in equal counts"
            )
        pairs = [(Path(a), Path(d)) for a, d in zip(artifacts, duals)]
    if not pairs:
        raise VerificationError("no artifacts to verify")

    results = []
    for artifact, dual in pairs:
        if not artifact.exists():
            raise VerificationError(f"artifact not found: {artifact}")
        if not dual.exists():
            raise VerificationError(f"dual signature not found: {dual}")
        results.append(verify_artifact(
            artifact, dual,
            lms_public_path=lms_public,
            mldsa_public_path=mldsa_public,
        ))
    print(json.dumps(results, indent=2))
    if not all(result["dual_valid"] for result in results):
        return 1
    return 0


def _run_inspect(args) -> int:
    with _open_vault(args) as vault:
        lms = _load_lms(args, vault)
        report = {"vault": vault.describe(), "lms": lms.describe()}
        base = Path(args.mldsa_key)
        _, public = _mldsa_paths(base)
        metadata_path = base.with_suffix(".json")
        if public.exists():
            report["mldsa87"] = {
                "algorithm": "ML-DSA-87",
                "public_key": str(public),
                "public_key_sha256": sha256_bytes(public.read_bytes()),
            }
            if metadata_path.exists():
                report["mldsa87"].update(
                    json.loads(metadata_path.read_text(encoding="utf-8"))
                )
    print(json.dumps(report, indent=2))
    return 0


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Dual LMS and ML-DSA-87 release signing"
    )
    subparsers = parser.add_subparsers(dest="command", required=True)

    keygen = subparsers.add_parser("keygen", help="Generate sealed release keys")
    _add_key_arguments(keygen)
    _add_vault_arguments(keygen)
    keygen.add_argument("--lms-params", choices=PARAM_CHOICES,
                        default=DEFAULT_PARAMS)
    keygen.add_argument("--out-dir", default="release_signatures")

    sign = subparsers.add_parser("sign", help="Sign release artifacts")
    _add_key_arguments(sign)
    _add_vault_arguments(sign)
    sign.add_argument("--artifact", action="append", default=[])
    sign.add_argument("--docker-manifest", action="append", default=[])
    sign.add_argument("--out-dir", default="release_signatures")
    sign.add_argument("--allow-placeholder", action="store_true")
    sign.add_argument("--require-real", action="store_true")

    verify = subparsers.add_parser("verify", help="Verify dual signatures")
    verify.add_argument("--artifact", action="append", default=[])
    verify.add_argument("--dual", action="append", default=[])
    verify.add_argument("--artifacts-dir", default=None)
    verify.add_argument("--artifact-dir", default=None,
                        help="Directory holding the artifacts when the "
                             "signatures live elsewhere")
    verify.add_argument("--lms-key", default=None)
    verify.add_argument("--mldsa-key", default=None)
    verify.add_argument("--lms-pub", default=None)
    verify.add_argument("--mldsa-pub", default=None)

    inspect = subparsers.add_parser("inspect", help="Show key metadata")
    _add_key_arguments(inspect)
    _add_vault_arguments(inspect)

    return parser


def _legacy_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Legacy dual LMS and ML-DSA-87 release signing"
    )
    parser.add_argument("--artifact", action="append", default=[])
    parser.add_argument("--docker-manifest", action="append", default=[])
    parser.add_argument("--out-dir", default="release_signatures")
    parser.add_argument("--lms-key", default=None)
    parser.add_argument("--mldsa-key", default=None)
    parser.add_argument("--mldsa-backend", choices=("openssl", "liboqs"),
                        default=None)
    parser.add_argument("--lms-state", default=None,
                        help="Deprecated; the sealed ledger replaces it")
    parser.add_argument("--verify", action="store_true")
    parser.add_argument("--gitian-descriptor", action="store_true")
    parser.add_argument("--project-name", default="bitshares")
    parser.add_argument("--version", default="1.0.0-pq")
    parser.add_argument("--vault", choices=("softhsm", "none"),
                        default="softhsm")
    parser.add_argument("--hsm-module", default=None)
    parser.add_argument("--hsm-token", default=None)
    parser.add_argument("--hsm-pin-file", default=None)
    parser.add_argument("--allow-plaintext-keys", action="store_true")
    parser.add_argument("--allow-placeholder", action="store_true")
    parser.add_argument("--require-real", action="store_true")
    parser.add_argument("--lms-pub", default=None)
    parser.add_argument("--mldsa-pub", default=None)
    parser.add_argument("--artifacts-dir", default=None)
    parser.add_argument("--artifact-dir", default=None)
    parser.add_argument("--dual", action="append", default=[])
    return parser


def _run_legacy(argv: Sequence[str]) -> int:
    args = _legacy_parser().parse_args(argv)
    if args.gitian_descriptor:
        result = generate_gitian_descriptor(
            Path(args.out_dir), args.project_name, args.version, args.artifact
        )
        print(json.dumps(result, indent=2))
        if not args.artifact:
            return 0
    if not args.lms_key or not args.mldsa_key:
        raise SigningError("--lms-key and --mldsa-key are required")
    if args.verify:
        return _run_verify(SimpleNamespace(
            artifact=args.artifact,
            dual=args.dual,
            artifacts_dir=args.artifacts_dir,
            artifact_dir=args.artifact_dir,
            lms_key=args.lms_key,
            mldsa_key=args.mldsa_key,
            lms_pub=args.lms_pub,
            mldsa_pub=args.mldsa_pub,
        ))
    return _run_sign(SimpleNamespace(
        artifact=args.artifact,
        docker_manifest=args.docker_manifest,
        out_dir=args.out_dir,
        lms_key=args.lms_key,
        mldsa_key=args.mldsa_key,
        mldsa_backend=args.mldsa_backend,
        vault=args.vault,
        hsm_module=args.hsm_module,
        hsm_token=args.hsm_token,
        hsm_pin_file=args.hsm_pin_file,
        allow_plaintext_keys=args.allow_plaintext_keys,
        allow_placeholder=args.allow_placeholder,
        require_real=args.require_real,
    ))


def main(argv: Optional[Sequence[str]] = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    try:
        if argv and argv[0] in {"keygen", "sign", "verify", "inspect"}:
            args = _build_parser().parse_args(argv)
            if args.command == "keygen":
                return _run_keygen(args)
            if args.command == "sign":
                return _run_sign(args)
            if args.command == "verify":
                return _run_verify(args)
            return _run_inspect(args)
        return _run_legacy(argv)
    except PlaceholderRefused as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 3
    except (VerificationError, LmsStateError, LmsBusyError,
            LmsExhaustedError, VaultIntegrityError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    except (SigningError, LmsError, MlDsaError, VaultError,
            FileNotFoundError, OSError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 2
