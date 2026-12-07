# AGENTS.md

Guidance for AI coding agents working in this repository (bitshares-core).

## Language and authorship
- All commits, code comments and Markdown files are written in **English**.
- Commits are authored by the repository owner (pi314x). Do not add AI tools as authors or
  co-authors.

## Task workflow
- Open implementation tasks are listed in `TASKS.md`. Work through them in order. Commit each
  finished task on its own and tick its box in the same commit.
- Open questions, missing decisions and work outside the code go into `BLOCKERS.md`. Do not
  guess an answer to them.

## Build
- CMake project; out-of-source build: `mkdir build && cd build && cmake .. && make -j$(nproc)`.
- Tests are Boost.Test based and live under `tests/`.
- fc (in `libraries/fc`) requires **OpenSSL >= 3.5** for its post-quantum layer. Build the
  pinned release with `libraries/fc/scripts/build-openssl-pq.sh <prefix>` and configure with
  `-DOPENSSL_ROOT_DIR=<prefix>`; consensus builds add `-DFC_PQ_REQUIRE_PINNED_OPENSSL=ON`.
  See the BitShares build tutorials (https://docs.bitshares.dev/en/master/bts_guide/tutorials/index.html)
  for the remaining dependencies.
- `libraries/fc` points to `pi314x/bitshares-fc` (branch `post-quantum-migration-plan`).
  Without a full submodule checkout of `docs`, configure with `-DMANUAL_SUBMODULES=1`.
- CI (`.github/workflows/build-and-test.ubuntu-*.yml`, `sonar-scan.yml`) runs on Ubuntu 24.04 and
  builds the pinned OpenSSL through `.github/actions/openssl-pq`. The Dockerfile builds it as
  well and configures a consensus build (`FC_PQ_REQUIRE_PINNED_OPENSSL=ON`).

## Ongoing work: post-quantum migration
- Plan: `POST_QUANTUM_MIGRATION.md` (review log: `POST_QUANTUM_REVIEWS.md`) in bitshares-core; fc-specific notes in `POST_QUANTUM.md`
  in bitshares-fc.
- Follow NIST standards only: FIPS 203 (ML-KEM), FIPS 204 (ML-DSA), FIPS 205 (SLH-DSA),
  FIPS 206 (FN-DSA, once final), SP 800-227 (hybrid KEM), and the NIST IR 8547 timeline.
- Consensus rules: every protocol change must sit behind a hardfork time
  (`libraries/chain/hardfork.d/`) and must not change how historical blocks validate.
- Consensus-critical PQ verification must use the two pinned implementations (vendored PQ
  Code Package and the pinned OpenSSL release), never whatever system library version
  happens to be installed.
- BSIP drafts live in `bsip-drafts/` (PQ-0, PQ-A … PQ-F). Keep them consistent with the plan
  when either changes.
- Phase 2 (non-consensus) wallet code is in `libraries/wallet/wallet_pq.cpp`; tests are the
  `cli_pq_*` cases in `tests/cli/main.cpp`. Rules there:
  - The PQ master seed is stored only encrypted (`wallet_data::pq_cipher_seed`, separate from
    `cipher_keys`, so older wallet files stay readable) and is wiped from memory on `lock`.
  - Recovery keys are never derived from the master seed and never stored; the role
    `recovery` is refused.
  - A light-profile (password-derived) seed may only derive the ML-DSA-65 `active` key.
- The P2P post-quantum handshake (`pq_handshake_message`, `libraries/net/node.cpp`) must stay
  optional and negotiated: send it only to peers whose hello offered `pq_kem_ek`, after our own
  hello is queued, and never require it from peers. Key changes happen only at message
  boundaries (`message_oriented_connection::schedule_send_key_change` / `set_recv_key`, the
  latter only from `on_message`). `app_test/three_node_network` covers hybrid and legacy peers.
- HF-PQ1 consensus code uses `HARDFORK_PQ1_TIME` / `HARDFORK_PQ1_PASSED` (placeholder date
  2100-01-01; never move it earlier without a scheduled, accepted BSIP). Protocol building
  blocks are in `libraries/protocol/pq.hpp`. Rules:
  - `public_key_type` stays 33 bytes; a commitment is `(0x10 + scheme id) || SHA3-256(pk)`.
    Do not change `operator fc::ecc::public_key()` or any existing validation path for
    legacy keys.
  - Every new chain parameter goes into `chain_parameters::ext` with a validation in
    `chain_parameters::validate` and a hardfork guard in `proposal_evaluator.cpp`.
  - New consensus behaviour needs tests before, at and after the hardfork time.
  - v2 transactions: `signed_transaction::v2_signatures` is in memory only. Anything that
    serializes a transaction in the v1 layout drops it: use `signed_transaction_v2` on the
    wire and the block header extension in blocks. Any code path that takes transactions out
    of a block (pop, fork switch, re-apply) must call `signed_block::attach_v2_signatures()`;
    `database::_apply_block` does this itself and treats the header as the only source.
  - PQ-B canaries: detection must stay independent of signature checking (replay and
    block production skip it). It uses the required authorities of applied operations
    (`database::pq_detect_canary`), called for top-level and proposed operations. Canary
    state lives in `global_property_object::pq_state`; changing object layouts needs a
    `GRAPHENE_CURRENT_DB_VERSION` bump.
  - PQ-C delays: operations that run through `_apply_transaction` or `push_proposal` go
    through `database::pq_apply_or_defer`. Chain-internal operations
    (`try_push_virtual_operation`) are never delayed. A new operation that changes spending
    power must be added to `pq_classify_change` (`libraries/chain/db_pq.cpp`).
  - Witness PQ block keys: `witness_object::pq_signing_keys`, set via
    `witness_update_pq_keys_operation`. Block PQ signatures cover
    `signed_block_header::pq_digest()` (header without the PQ signatures) and are added
    before the ECDSA signature. Keys of schemes in `database::pq_disabled_schemes()` are not
    required. The witness node reads `pq-private-key` options; never log those seeds.
  - Memo v2 (PQ-E): `account_options::ext::memo_pq_key`, `transfer_operation::ext::memo_v2`.
    When turning an `extensions_type` field into `extension<ext>`, keep
    `optional<void_t> null_ext` as the first member so that historical encodings re-serialize
    byte for byte.
  - HF-PQ2 / HF-PQ3 (PQ-F) use `HARDFORK_PQ2_TIME` / `HARDFORK_PQ3_TIME` (placeholders two and
    three years after HF-PQ1, so that HF-PQ1 tests with delays up to 365 days do not cross
    them). Operation-level rules belong in `pq_check_sunset_rules` (`db_pq.cpp`), which is
    applied to top-level and proposed operations; one-time transition steps go in
    `database::apply_pq3_sunset`.
  - PQ-D recovery: a `pq_recovery_object` freezes its account (`database::is_pq_frozen`).
    The freeze is enforced through the required active/owner authorities in
    `pq_check_operation_allowed`, so new operations are covered automatically; only
    `recovery_contest_operation` is exempt. Every way a recovery ends goes through
    `database::complete_pq_recovery`, which also spends (clears) the commitment.
  - PQ-D sentinels and vaults: a sentinel freeze (`pq_sentinel_freeze_object`) also counts in
    `is_pq_frozen`. Vault delays are applied in `pq_classify_change`; an operation that
    protects accounts (sentinel, guardian, recovery-key operations) must be added to its
    `protective` list, otherwise a vault would delay it as well.
  - PQ-B §4 (disabled schemes): code that checks signatures against account authorities
    must take the authorities from `pq_authority_view` (`pq_rules.hpp`), not from
    `account_object::active/owner` directly, so that dual-family accounts keep working with
    the remaining family. The family-loss delay sits in `pq_classify_change`; the freeze of
    single-family accounts sits in `pq_check_operation_allowed`.
  - History anchor (PQ-C §6): `database::apply_pq_history_anchor` runs for every applied
    block and appends its id to `dynamic_global_property_object::pq_history_frontier` until
    the anchor block. Any new header extension field must keep `pq_digest()` covering it,
    and tests that rebuild blocks must re-sign them (`sign_pq`, then `sign`).
  - State hash (PQ-C-1, `database::compute_pq_state_hash`): it hashes every object of spaces 1
    and 2. A new object type, or a new field written by a plugin or depending on a node option
    or skip flag, must be added to its exclusion or normalization lists (and to
    `bsip-drafts/bsip-pq-c-state-hash.md` and the reference test) or nodes will disagree on
    the anchor block.
  - `database::precompute_parallel` caches the keys of v2 signatures taken from the block
    header (`precompute_v2_signature_keys`). Any change to `signed_block::attach_v2_signatures`
    must keep both in step: the cache must hold exactly the keys of the signatures that are
    attached later.
  - Committee approvals (PQ-C §7) go through `pq_counted_approvals`. Legacy tests that jump
    past `pq_liveness_time()` rely on its liveness guard (fewer than
    `min_committee_member_count` PQ-ready members: every approval counts).
  - Block size load test: `performance_test -t pq_block_load_tests`
    (`tests/performance/pq_block_load_test.cpp`, settings `PQ_LOAD_*`). It is not run in CI.
    Run it after changes to v2 transactions, the block sidecar or `precompute_parallel`. Results
    from the reference hardware go into `tests/performance/pq_block_load_results/`.
  - New `db_*.cpp` files must also be added to the unity build in
    `libraries/chain/database.cpp`.
  - Release checkpoints (PQ-C §6): `pq_block_id_v2` hashes the whole serialized
    `signed_block`, so any change to the block's serialization changes every v2 id and
    invalidates the checkpoints of earlier releases. Never commit release key seeds; only
    commitments go into `libraries/app/pq_release/release_keys.json`.
  - PQ-D model (`formal/pq_account_security/`): a rule change in the chain's account security
    must be made in `model_check.py` and `PQAccountSecurity.tla` too; then regenerate the
    traces (`model_check.py --export-traces tests/tests/pq_model_traces.hxx`), run
    `tlc_check.sh` and `chain_test -t pq_model_trace_tests`. CI fails on stale traces.

## Test pitfalls (chain_test)
- `generate_block()` / `generate_blocks()` undo and re-apply pending transactions: objects created
  by a pending transaction are recreated, so references to them dangle afterwards. Keep ids, not
  references, across block generation, and call `generate_block()` before a direct `db.modify`.
  This also holds after a failed `PUSH_TX`: it leaves the pending undo session open, and a
  direct `db.modify` made then is undone with the next block.
- `operation_get_required_authorities` always lists the fee payer as an active authority, even for
  operations that need the owner authority; check the owner set before treating an account as
  acting with its active authority.

## Security rules for agents (AI- and quantum-resilience)
- Never implement cryptographic primitives yourself. Use only the vendored, pinned
  implementations, through `fc::pq` / `fc::ecc`.
- Changes to crypto code, `vendor/`, `libraries/protocol`, `libraries/chain` or
  `hardfork.d` must be marked for **two human reviewers**. Agent-generated changes in
  these areas are drafts until a human has reviewed them.
- Every new key or signature format must carry a scheme id (crypto-agility). Never
  hard-code a single algorithm.
- New hashes in protocol formats must be 256 bits or longer.
- Every parser must enforce size limits before it allocates memory. Add a fuzz target
  for every new deserializer.
- Never log, print or serialize private keys or seeds unencrypted. The only exception is an
  explicit export command that returns a secret to the user who asked for it (e.g.
  `dump_private_keys`, `pq_export_master_seed`, `pq_generate_recovery_key`); never write such
  values to log files.
