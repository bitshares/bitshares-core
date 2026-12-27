#!/usr/bin/env python3
"""Dual LMS and ML-DSA-87 release signing entry point.

The implementation lives in ``tooling/release_signing``. This wrapper keeps
the historical ``tooling/release_sign.py`` path working for existing release
scripts.

Usage:
    release_sign.py keygen --lms-key NAME --mldsa-key NAME
    release_sign.py sign --artifact FILE --lms-key NAME --mldsa-key NAME
    release_sign.py verify --artifact FILE --dual FILE --lms-pub FILE --mldsa-pub FILE
    release_sign.py inspect --lms-key NAME --mldsa-key NAME
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from release_signing.cli import main  # noqa: E402


if __name__ == "__main__":
    sys.exit(main())
