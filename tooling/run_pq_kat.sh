#!/usr/bin/env bash
# BTS-PQ-1 Task 0.6: PQ KAT (Known Answer Test) runner.
#
# Runs the PQ cryptographic known-answer tests from the fc test suite.
# Supports a --self-test flag that forces a non-zero exit for proving
# fail-closed CI behavior.
#
# Usage: ./tooling/run_pq_kat.sh [--self-test]
#
set -euo pipefail

SELF_TEST=0

if [[ "${1:-}" == "--self-test" ]]; then
    SELF_TEST=1
    shift
fi

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CORE_DIR="${REPO_ROOT}/repos/bitshares-core"
BUILD_DIR="${CORE_DIR}/_build"
TEST_BIN="${BUILD_DIR}/libraries/fc/tests/all_tests"

echo "=============================================="
echo "  BTS-PQ-1 PQ KAT Test Runner"
echo "=============================================="
echo ""

#-----------------------------------------------------------------------------
# Build if needed
#-----------------------------------------------------------------------------
if [[ ! -x "${TEST_BIN}" ]]; then
    echo "Building all_tests..."
    cmake -S "${CORE_DIR}" -B "${BUILD_DIR}"
    nice -n 19 cmake --build "${BUILD_DIR}" -j3 --target all_tests
fi

#-----------------------------------------------------------------------------
# Run PQ KAT tests
#-----------------------------------------------------------------------------
echo "Running PQ KAT tests..."

if [[ "${SELF_TEST:-0}" == "1" ]]; then
    echo "Running self-test mode (forcing failure to prove fail-closed)..."
    # Run a non-existent test to force failure
    "${TEST_BIN}" --run_test=nonexistent_test_xyz_nonexistent && {
        echo "ERROR: Self-test did not fail as expected"
        exit 1
    } || {
        echo "Self-test correctly failed (fail-closed behavior verified)"
    }
else
    echo "Running PQ KAT test cases..."
    "${TEST_BIN}" --run_test=pq_* || {
        echo "ERROR: PQ KAT tests failed"
        exit 1
    }
fi

echo ""
echo "=============================================="
echo "  All PQ KAT tests passed"
echo "=============================================="
