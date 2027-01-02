#!/usr/bin/env python3
"""Verify dual LMS and ML-DSA-87 release signatures.

Verification uses public keys only. It checks the artifact size, SHA-256,
SHA-384, both signatures, and the public key fingerprints recorded in the
dual JSON record.

Usage:
    verify_release.py --artifact FILE --dual FILE --lms-pub FILE --mldsa-pub FILE
    verify_release.py --artifacts-dir DIR --lms-pub FILE --mldsa-pub FILE
    verify_release.py --manifest MANIFEST --lms-pub FILE --mldsa-pub FILE
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from release_signing.dual import verify_artifact  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify dual LMS and ML-DSA-87 release signatures"
    )
    parser.add_argument("--artifact", action="append", default=[])
    parser.add_argument("--dual", action="append", default=[])
    parser.add_argument("--manifest", default=None,
                        help="JSON manifest listing artifact/dual pairs")
    parser.add_argument("--artifacts-dir", default=None)
    parser.add_argument("--artifact-dir", default=None,
                        help="Directory holding the artifacts when the "
                             "signatures live elsewhere")
    parser.add_argument("--lms-pub", required=False,
                        help="LMS public key file")
    parser.add_argument("--mldsa-pub", required=False,
                        help="ML-DSA-87 public key PEM")
    args = parser.parse_args()

    pairs = []
    if args.manifest:
        manifest_path = Path(args.manifest)
        if not manifest_path.exists():
            print(f"ERROR: manifest not found: {manifest_path}", file=sys.stderr)
            return 1
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if not isinstance(manifest, list):
            print("ERROR: manifest must be a JSON array of {artifact, dual} pairs",
                  file=sys.stderr)
            return 1
        for entry in manifest:
            artifact = Path(entry["artifact"])
            dual = Path(entry["dual"])
            # Resolve relative paths relative to the manifest's directory
            if not artifact.is_absolute():
                artifact = manifest_path.parent / artifact
            if not dual.is_absolute():
                dual = manifest_path.parent / dual
            pairs.append((artifact, dual))
    elif args.artifacts_dir:
        directory = Path(args.artifacts_dir)
        if not directory.is_dir():
            print(f"ERROR: not a directory: {directory}", file=sys.stderr)
            return 1
        artifact_root = (
            Path(args.artifact_dir) if args.artifact_dir else directory
        )
        for dual_path in sorted(directory.glob("*.dual.json")):
            artifact = artifact_root / dual_path.name[: -len(".dual.json")]
            pairs.append((artifact, dual_path))
    else:
        if len(args.artifact) != len(args.dual):
            print("ERROR: --artifact and --dual must be supplied in equal counts",
                  file=sys.stderr)
            return 1
        pairs = [(Path(a), Path(d)) for a, d in zip(args.artifact, args.dual)]

    if not pairs:
        print("ERROR: no artifacts to verify", file=sys.stderr)
        return 1

    results = []
    for artifact, dual in pairs:
        if not artifact.exists():
            print(f"ERROR: artifact not found: {artifact}", file=sys.stderr)
            return 1
        if not dual.exists():
            print(f"ERROR: dual signature not found: {dual}", file=sys.stderr)
            return 1
        results.append(verify_artifact(
            artifact, dual,
            lms_public_path=Path(args.lms_pub) if args.lms_pub else None,
            mldsa_public_path=Path(args.mldsa_pub) if args.mldsa_pub else None,
        ))

    print(json.dumps(results, indent=2))
    if not all(result["dual_valid"] for result in results):
        print("ERROR: one or more dual signatures failed verification",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
