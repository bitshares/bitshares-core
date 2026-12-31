# post-quantum-bitshares Branch — Deviation Register

This branch carries the BTS-PQ-1 hard fork (WP-C0..C6) and BTS-PQ-S1 stealth/Track-B merge (WP-S1-A..H). All deviations from external standards (FIPS 203/204/205, SP 800-56C, CNSA 2.0) and the A3 Repair Specification are recorded here.

## External Standards Deviations

| ID | Standard | Deviation | Rationale | Status |
|----|----------|-----------|-----------|--------|
| D-STD-01 | FIPS 204 (ML-DSA-87) | SLH-DSA reserved as agility slot (tag 2 in pq_public_key_type) | SLH-DSA is FIPS 205 stateless; reserved for future migration path per CNSA 2.0 agility | Documented |
| D-STD-02 | SP 800-56C Rev 2 | Hybrid combiner uses concatenation KDF (SHA-384) instead of HKDF | Legacy chain parameter format requires fixed-size output; HKDF would change wire format | Documented |
| D-STD-03 | CNSA 2.0 | AES-256-GCM used for symmetric encryption (not AES-256-CBC) | GCM provides authenticated encryption; required for memo confidentiality | Accepted |

## A3 Repair Specification Deviations

| ID | A3 Section | Deviation | Rationale | Status |
|----|------------|-----------|-----------|--------|
| D-A3-01 | §2.2 | pq_public_key_type tag 1 (ML-DSA-65) reserved but not implemented | ML-DSA-65 not in CNSA 2.0; reserved for potential future downgrade path | Documented |
| D-A3-02 | §2.5 | OpenSSL 3.5 reference backend; AWS-LC as secondary (FC_PQ_BACKEND_AWSLC) | AWS-LC provides constant-time primitives; OpenSSL 3.5 is system default on Ubuntu 24.04 | Implemented |
| D-A3-03 | §3.3 | state_hash_tests.cpp missing (coverage gap) | Canonical state hash implemented but test file not created | FIXME filed |
| D-A3-04 | §3.7 | High-tier Argon2id 80-bit enforcement deferred to protected profile (Fork 2) | Protected profile (BSIP-150) not yet implemented; light tier 60-bit enforced | Documented |

## S1 Stealth/Track-B Deviations

| ID | Spec | Deviation | Rationale | Status |
|----|------|-----------|-----------|--------|
| D-S1-01 | BSIP-112 | HARDFORK_STEALTH_TIME = 1940630400 (placeholder) | Requires two human reviewers (EXT-1); actual activation governed by committee vote | Blocked |
| D-S1-02 | BSIP-113 | Swap operations (stealth 117, op 125) removed per D-10 | V4 swap (S14) deleted from work-package index; stealth_explicit_spend replaces swap logic | Implemented |
| D-S1-03 | BSIP-115 | PQ_DISABLE_CONFIDENTIAL_BIT (0x40) not set in disabled_pq_schemes | BSIP-141 exit-window and S1 ladder are mutually exclusive; S1 governs post-PQ confidential ops | Implemented |
| D-S1-04 | BSIP-113 | ObjectId serialization: JS uses 8-byte uint64, C++ uses varint instance | Pre-existing difference in js_operation_serializer; cases 15-16 skipped in interop | Documented |

## Gate G1 Status (Not Passed)

| Condition | Status | Evidence |
|-----------|--------|----------|
| R7-PR-01: Mainnet replay validated | Blocked | External coordination needed |
| R7-PR-02: 30-day testnet use | Blocked | Requires JS 3.x + Python 0.8 release |
| R7-PR-03: 80% witnesses committed | Blocked | External coordination needed |
| R7-PR-04: Two explorers rendering PQ txs | Blocked | External coordination needed |
| PO-02: Exchange conformance passing | Blocked | External coordination needed |
| RS-12-001: Real mainnet block log | Blocked | External coordination needed |

## Critical Findings Open (from FINAL_AUDIT_REPORT_20261231.md)

| ID | Finding | Status |
|----|---------|--------|
| BLOCKER-3 | PQ op gates use compile-time macro not on-chain latch | Open |
| BLOCKER-5 | recovery_commitment tag 80 is fee-taking no-op | Open |
| BLOCKER-6 | account_migrate_pq checks new authority not current state | Open |
| AR9-009 | Witness PQ registration optional, no post-activation floor | Open |
| AR9-019 | JS scoped_pq_format default emits PQ fields on pre-latch chains | Open |

## Resolved Critical Findings

| ID | Finding | Resolution |
|----|---------|------------|
| R4-PM-06 | Registry binding/codec | Fixed in fc submodule |
| R4-PM-07 | Confidential exit window | Fixed in confidential_evaluator.cpp |
| GLM F18 | PQ pre-verification | Dual-verifier enforcement added |
| Qwen C4 | End-to-end PQ authority tests | 4/4 pass |
| AD-33 | Entropy floor | Light tier 60-bit enforced in unlock/set_password |
| AD-03 | AWS-LC native backend | Implemented in mldsa.cpp, mlkem.cpp, slhdsa.cpp |
| R0-CM-01 | fc submodule gitlink | Resolved |
| R3-CP-01 | Dual verifier enforcement | FC_PQ_REQUIRE_DUAL_VERIFIER #error guard + liboqs secondary |

## Test Status

All core test suites pass:
- stealth_activation_tests: 11/11
- stealth_replay_vector_tests: 4/4
- stealth_swap_disabled_tests: 6/6
- pq_memo_tests: 9/9
- p2p_node_tests: 4/4
- operation_unit_tests: 15/15
- governance_invariant_tests: 4/4
- format_serving_tests: PASS
- activation_tests: PASS
- serialization_tests: PASS
- pq_signature_store_tests: 19/19
- pq_witness_tests: 5/5

JS: 315 tests passing (PQ/wire tests all passing)
Python: 257 tests passing (PQ fidelity tests all passing)

Wire byte-identity verified for cases 1, 7, 8, 11, 12 across C++/JS/Python.

## Build Requirements

- Ubuntu 24.04
- Boost 1.83+
- OpenSSL 3.5
- CMake 3.16+
- C++20
- nice -n 19 -j3 for all builds

## Merge Order

This branch merges to `litepresence/bitshares-core` `post-quantum-bitshares` via the git proxy at `http://github-git-auth:8084/`. The fc submodule is pinned to `post-quantum-bitshares` @ 4d8bf24.