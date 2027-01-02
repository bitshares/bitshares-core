"""Gitian descriptor helper kept for the legacy release workflow."""

from __future__ import annotations

import json
import os
from pathlib import Path


def generate_gitian_descriptor(out_dir: Path, project_name: str,
                               version: str, targets: list) -> dict:
    """Write a Gitian descriptor template for reproducible PQ builds."""
    descriptor = {
        "name": project_name,
        "version": version,
        "build": {"memory": "4096", "os": "ubuntu-24.04"},
        "environment": {
            "BOOST_VERSION": "1.83.0",
            "OPENSSL_VERSION": "3.5.10",
            "CMAKE_VERSION": "3.31.6",
            "FC_PQ_IMPL": "openssl",
        },
        "inputs": [{
            "name": "boost",
            "url": (
                "https://boostorg.jfrog.io/artifactory/main/release/"
                f"{os.environ.get('BOOST_VERSION', '1.83.0')}/source/"
                f"boost_{os.environ.get('BOOST_VERSION', '1_83_0')}.tar.bz2"
            ),
        }],
        "scripts": [
            "build/gnulib.sh", "build/boost.sh", "build/openssl.sh",
            "build/cmake.sh", "build/main.sh",
        ],
        "packages": [
            "build-essential", "cmake", "libboost-dev", "libssl-dev",
            "libzstd-dev",
        ],
        "signing": {
            "lms_key": "lms-release",
            "mldsa_key": "mldsa-release",
            "dual_sign": True,
        },
    }
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    descriptor_path = out_dir / f"{project_name}-gitian.json"
    descriptor_path.write_text(json.dumps(descriptor, indent=2) + "\n",
                               encoding="utf-8")
    return {
        "descriptor": str(descriptor_path),
        "version": version,
        "targets": targets,
    }
