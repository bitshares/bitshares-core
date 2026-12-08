# Blockers

Open questions and items that cannot be finished in code. Each entry says what is needed
and who can decide. Tasks are listed in `TASKS.md`.

## Decisions needed

- **Light profile as the default for active authorities** (plan §7.4, "Making transfers
  lighter"). A light transfer is 5.3 kB, a dual one 13.2 kB: with the light profile as the
  default, blocks carry 2.5 times as many transfers. Day-to-day spending then rests on one
  algorithm family until a canary or a hardfork reacts. The owner stays dual-family, and the
  recovery commitment is mandatory. Needed: a decision by the committee and the wallet
  developers on the default, and on which accounts should keep dual active authorities
  (e.g. above a balance, or vault accounts).
- **Fee for the on-chain key registry** (`pq_key_register_fee`, PQ-E §6, task 8). It pays
  for permanent state of about 2 kB per key. Needed: a value from the committee. The code
  takes it as a chain parameter.
- **Signature fee for key references** (plan §6.8 and §7.4 "Comparison with Bitcoin", PQ-A
  §7, PQ-E §6, task 8). The signature fee is charged per signature and scheme. Each
  signature carries its public key today, so the fee also covers the key's bytes. With the
  key registry, a signature that references its key is ~1.9 kB smaller but pays the same
  fee, so the fee gives wallets no reason to register keys and use references. Bitcoin's
  SegWit shows that pricing signature bytes separately steers wallets. Options: a separate
  (lower) fee per signature with a reference, or a fee per signature byte. Either way the
  fee stays computable before signing. Needed: a decision by the committee before task 8
  fixes the fee rules.

- **Fee discount for upgrading** (plan §9, Phase 4; §8.5 "fee incentives"). The plan names
  a fee discount for accounts that migrate, but it fixes neither the size, the duration,
  the operations it applies to, nor whether it is a consensus rule or a committee fee
  schedule change. Needed: a decision by the committee or a BSIP amendment to PQ-F.
- **Block size steps and `MAX_MESSAGE_SIZE`** (plan §7.4, PQ-A §5). The plan raises the
  limit in steps (2 → 4 → 8 MB), driven by measured demand and load tests on the reference
  witness hardware. The P2P message limit has to go up in a coordinated release before any
  step. Needed: load test results and a release decision. The block size itself is already
  a committee parameter.
  The load test exists (`performance_test -t pq_block_load_tests`, plan §7.4). A first run on
  a 4-vCPU cloud VM found two things. Bandwidth, not post-quantum verification, limits
  post-quantum blocks. Small ECDSA transactions are the CPU worst case, and they already
  exceed the 1 s budget at 2 MiB. Still needed: runs on the reference witness hardware, a
  measured link bandwidth and hop count for the witness network, and a decision on whether v1
  transactions get their own per-block limit before HF-PQ3. Signatures are over 99 % of a
  post-quantum block and cannot be pruned in the HF-PQ1 block format (BSIP PQ-A §5). Full
  8 MiB blocks would add ~88 TB per year to every full node. Whether a pruning hardfork is
  needed with the 8 MiB step is part of the decision.
- **macOS and Windows CI are disabled in the repository settings** (tasks 6 and 7). The
  workflows `macOS` (bitshares-core and bitshares-fc) and `Windows MinGW64` (bitshares-core)
  have the state `disabled_manually`, so the fixed workflow files have not run in CI yet.
  Enabling them is the repository owner's decision (macOS runner minutes are billed at a
  higher rate). Checked locally instead: OpenSSL 3.5.10, the vendored post-quantum sources
  and fc's `src/crypto/pq.cpp` cross-compile with MinGW-w64 13.2; macOS was not tested.

## Outside the code

- Human review (two reviewers for consensus code) and the two external audits.
- Timing measurements on dedicated hardware, including aarch64 with and without DIT.
- Final hardfork times (`HARDFORK_PQ1_TIME`, `HARDFORK_PQ2_TIME`, `HARDFORK_PQ3_TIME`) and
  the published canary seed (release decisions; the code has placeholders).
- Real release keys for the compiled-in checkpoint key list (`programs/pq_release_tool`).
- OSS-Fuzz: a maintainer contact in `bitshares-fc/oss-fuzz/project.yaml`, then acceptance by
  the OSS-Fuzz team.
- FN-DSA (FIPS 206 is not final) and HQC (no FIPS 207 draft published yet). FN-DSA-512 would
  bring a light transfer with the key registry to about 0.7 kB (plan §7.4), so it is worth
  adding as a new scheme id once FIPS 206 is final.
- Stateful hash-based signatures, in particular Bitcoin's SHRINCS proposal (324 bytes for a
  key's first signature), are ruled out (plan §2.1 and §7.4). Reasons: BitShares keys sign
  far more often than SHRINCS's small sizes assume, a second live copy of a key (such as a
  standby witness node) would reuse one-time keys, and there is no NIST standard. Watched,
  not planned. Reconsider only if NIST standardizes such a scheme with protection against
  state reuse, and it stays small for keys that sign thousands of times.
- Wallet alerts for owner changes and recoveries (plan §8.2) belong in the GUI wallets,
  which are not part of these repositories. The CLI wallet already shows the state
  (`pq_get_pending_changes`).
