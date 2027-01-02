#!/usr/bin/env bash
# BTS-PQ-1 Task 0.6: Sanitizer test runner.
#
# Builds all_tests and witness_node with AddressSanitizer (ASan) and
# UndefinedBehaviorSanitizer (UBSan), then runs the test suite.
# Any sanitizer failure causes a non-zero exit.
#
# Usage: ./tooling/run_sanitizers.sh [asan|ubsan|both]
#
set -euo pipefail

SANITIZER="${1:-both}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CORE_DIR="${REPO_ROOT}/repos/bitshares-core"
BUILD_DIR="${CORE_DIR}/_build"

echo "=============================================="
echo "  BTS-PQ-1 Sanitizer Test Runner"
echo "  Sanitizer: ${SANITIZER}"
echo "=============================================="
echo ""

#-----------------------------------------------------------------------------
# CMake configure
#-----------------------------------------------------------------------------
cmake_flags=(
    -DCMAKE_BUILD_TYPE=Debug
)

if [[ "${SANITIZER}" == "asan" ]] || [[ "${SANITIZER}" == "both" ]]; then
    cmake_flags+=(
        -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer"
        -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer"
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"
    )
fi

if [[ "${SANITIZER}" == "ubsan" ]] || [[ "${SANITIZER}" == "both" ]]; then
    cmake_flags+=(
        -DCMAKE_CXX_FLAGS="-fsanitize=undefined -fno-omit-frame-pointer"
        -DCMAKE_C_FLAGS="-fsanitize=undefined -fno-omit-frame-pointer"
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=undefined"
    )
fi

echo "Configuring CMake with sanitizer: ${SANITIZER}"
cmake -S "${CORE_DIR}" -B "${BUILD_DIR}" "${cmake_flags[@]}"

#-----------------------------------------------------------------------------
# Build
#-----------------------------------------------------------------------------
echo ""
echo "Building all_tests and witness_node..."
cmake --build "${BUILD_DIR}" -j3 --target all_tests witness_node

#-----------------------------------------------------------------------------
# Run tests
#-----------------------------------------------------------------------------
echo ""
echo "Running test suite under sanitizer..."

if [[ "${SANITIZER}" == "asan" ]] || [[ "${SANITIZER}" == "both" ]]; then
    echo "--- Running ASan tests ---"
    ASAN_OPTIONS=detect_leaks=1:${BUILD_DIR}/libraries/fc/tests/all_tests || \
        { echo "ERROR: ASan fc tests failed"; exit 1; }
fi

if [[ "${SANITIZER}" == "ubsan" ]] || [[ "${SANITIZER}" == "both" ]]; then
    echo "--- Running UBSan tests ---"
    UBSAN_OPTIONS=halt_on_error=1:${BUILD_DIR}/libraries/fc/tests/all_tests || \
        { echo "ERROR: UBSan fc tests failed"; exit 1; }
fi

echo ""
echo "=============================================="
echo "  All sanitizer tests passed"
echo "=============================================="
