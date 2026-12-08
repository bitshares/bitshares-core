# Tasks

Open implementation tasks taken from `POST_QUANTUM_MIGRATION.md` and the BSIP drafts in
`bsip-drafts/`. Work through them in order. For each task: implement it following the repo
conventions (`AGENTS.md`), build, run the relevant tests, commit, and tick the box.
Questions that block a task, and items that cannot be done in code, go into `BLOCKERS.md`.

Checks for every task: the build must finish without new compiler warnings (there is no
separate linter; C++ type checking is the compiler), `git diff --check` must be clean, and the
affected test suites must pass (`chain_test`, `cli_test`, `app_test` in bitshares-core;
`all_tests` and `pq_test` in bitshares-fc).

- [x] **1. Signature fee in `get_required_fees`** (plan §6.8, PQ-A §7). Add an optional list of
  expected signature schemes, so that clients can compute the full required fee before they
  sign. Without the list the result stays exactly as it is now.
- [x] **2. Peer scoring for invalid post-quantum signatures** (plan §6.7). A peer that relays a
  transaction with a PQ signature that fails cryptographic verification is disconnected.
  Count only verification failures, because they do not depend on chain state. A signature
  of a disabled scheme, or one that does not match the required authorities, can be valid
  from the sender's point of view.
- [x] **3. Migration KPIs** (plan §8.5). Add a database API that returns the KPI counts,
  paged over accounts: accounts and stake migrated (ECDSA alone cannot satisfy owner and
  active), with a recovery commitment, plus witnesses and committee members migrated.
  Dashboards can then aggregate the pages.
- [x] **4. Feed producer readiness per asset** (plan §8.6). Add an API for the share of a
  market-issued asset's feed producers that have migrated, and a warning in the CLI wallet.
- [x] **5. Published test vectors** (plan §8.4). Add deterministic vectors for v2
  transaction serialization and digest, key commitments, dual-family signatures and the
  memo v2 KEM, with a test that recomputes them, for integrators in other languages.
- [x] **6. fc macOS CI runner** (bitshares-fc). Replace the retired `macos-11.0` runner, so
  that the macOS workflow and its OpenSSL symbol check run again.
- [x] **7. Core macOS and Windows CI** (found while doing task 6). The core macOS workflow runs on
  the retired `macos-11` runner and links OpenSSL 1.1. The Windows (MinGW) workflow builds
  OpenSSL 1.1.1w and downloads Boost from a host that no longer serves it. fc needs the
  pinned OpenSSL 3.5 for its post-quantum layer, so neither workflow can build today.
- [ ] **8. On-chain key registry** (plan §6.4 and §7.4, PQ-E §6; decided after the block size
  load test). Add `pq_key_register_operation` and `pq_key_object` (lattice keys only, unique
  by commitment, permanent), the `key_ref` extension of `pq_signature`, and the chain
  parameter `pq_key_register_fee`. Gate it by HF-PQ1 until HF-PQ1b is scheduled. A reference
  may only point to a key registered in an earlier block. Signature verification in the
  mempool and in `precompute_parallel` loads the key from the registry; an unknown
  reference is not a reason to disconnect a peer. Also: the database API (look up a key by
  commitment), the CLI wallet (register its own key, and use references automatically
  once the key is registered), the state hash lists (`compute_pq_state_hash` and
  `bsip-pq-c-state-hash.md`), a fuzz target for the extension, tests before, at and after
  the hardfork, and the load test (a profile with references) to confirm the size savings.
  The signature fee for references waits for a decision (`BLOCKERS.md`, "Signature fee for
  key references").
