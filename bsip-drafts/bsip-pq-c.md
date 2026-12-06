    BSIP: TBD (PQ-C)
    Title: Authority-change delays and history anchor
    Authors: pi314x
    Status: Draft
    Type: Protocol
    Created: 2026-12-05
    Discussion: TBD
    Requires: PQ-A
    Hardfork: HF-PQ1

# Abstract

From HF-PQ1 on, changes to owner authorities take effect only after 30 days, and changes
that grant spending power to another key (active authority, memo key, witness signing key,
custom authorities, withdraw permissions, special authorities) only after 48 hours. The
current owner can cancel them during the delay. Delays are measured in both time and blocks,
so a chain halt cannot run them out. HF-PQ1 also commits, in a PQ-signed block, to the
entire v1 history, so that history forged later with broken ECDSA keys is rejected.

# Motivation

- A stolen key, whether stolen by a quantum computer, a new mathematical attack or
  AI-assisted phishing, must not allow an instant takeover.
- **Q-day migration race:** when a CRQC appears, an attacker's best move is to "migrate"
  every ECDSA-only account to the attacker's own PQ keys. Delays make that impossible to do
  instantly, and the sunset (PQ-F) cancels pending ECDSA-signed changes.
- Today `account_update_operation` changes the active authority with only the active
  authority, so a stolen active key can lock the owner out immediately.
- After the sunset, a node syncing from scratch could be fed an alternative history signed
  with broken legacy witness keys (long-range attack).

# Specification

## 1. Owner changes

- An `account_update_operation` that changes the owner authority (or sets `owner_special_authority`)
  creates a **pending change** instead of applying immediately.
- It takes effect after `owner_change_delay`, at least **30 days** (hard floor; users may
  set a larger value through the account extension `owner_change_delay`; raising takes
  effect immediately, lowering is itself an owner change).
- From HF-PQ1b, PQ-D adds the 48 h path with a recovery co-signature.

## 2. Spending-power changes

The following are delayed by at least **48 hours** (hard floor):
- changes to the active authority or `active_special_authority`;
- changes to `memo_key`;
- changes to a witness signing key (`witness_update_operation`);
- `custom_authority_create_operation` and `custom_authority_update_operation` (BSIP 40);
- `withdraw_permission_create_operation` and `withdraw_permission_update_operation`.

The rules apply in the same way inside a proposal; the delay starts when the proposal
executes.

## 3. Pending changes

- New object `pending_authority_change_object { account, operation, submitted_time,
  submitted_block, effective_time, min_blocks, signed_by_ecdsa_only }`.
- New operations:
  - `pending_change_cancel_operation { account, change_id }`, authorised by the account's
    current owner authority (from HF-PQ1b also by the recovery key or a sentinel).
  - Execution is automatic in block processing when the change is due; it emits a virtual
    operation `pending_change_executed_operation`.
- At most **1 pending owner change** and **4 other pending changes** per account. Each
  creation pays a fee: the fee of the delayed operation itself, charged at submission
  (`pending_change_fee`; no extra fee: the limits above bound the pending changes).
- While a change is pending, the old authorities remain valid.

## 4. Halt-safe delays

A delay of duration `D` has passed only when **both**
- `head_block_time ≥ submitted_time + D`, **and**
- `head_block_num ≥ submitted_block + ceil(0.9 × D / block_interval)`.

## 5. Exemptions

- `committee-account`, `witness-account` and `relaxed-committee-account`: changes already go
  through committee proposals with a review period; the delays do not apply to these
  accounts themselves. The rules apply recursively to the member accounts.
- `null-account`, `temp-account`, `proxy-to-self`: exempt, unusable as today.
- Canary accounts (PQ-B §5.2): exempt.

## 6. History anchor

- The first block at or after `HARDFORK_PQ1_TIME` + 10 minutes (`pq_history_anchor_delay`)
  whose producer has post-quantum signing keys (of schemes that are not disabled) is the
  anchor block. The delay lets every node take the state snapshot (PQ-C-1) at the first block
  after HF-PQ1 well before the anchor's producer needs it. The anchor block MUST contain, in a
  header extension:
  - `v1_history_root`: the root of a binary SHA3-256 Merkle tree over all v1 block ids
    (leaf = `SHA3-256(0x00 ‖ block_id)`, node = `SHA3-256(0x01 ‖ left ‖ right)`, odd nodes
    promoted unchanged);
  - `state_hash`: SHA3-256 of the canonical serialization of the object database at the end
    of the last block before `HARDFORK_PQ1_TIME` (companion specification PQ-C-1,
    `bsip-pq-c-state-hash.md`).
- The anchor block MUST be signed with the witness's PQ signing keys (PQ-A §5). A witness
  without PQ keys cannot produce it; the next eligible witness does. Blocks of witnesses
  without PQ keys before the anchor block carry no anchor and are part of the v1 history.
  No other block may carry an anchor.
- Releases ship hard-coded checkpoints (block number → v2 id) signed by the release keys.
  The v2 id of a block is SHA3-256("BTS-BLOCK/v2" || serialized signed block). A checkpoint
  set (`pq_release_checkpoints`: chain id, release name, checkpoints) is signed over
  SHA3-256("BTS-CHECKPOINTS/v1" || chain id || release || checkpoints). A node accepts a set
  only with signatures of at least `threshold` (≥ 2) distinct release keys, covering both
  families (lattice and hash-based); a set that does not verify stops the node. A block at a
  checkpoint height must have the checkpointed v2 id. Release keys are PQ key commitments;
  their list is part of the release, not of the chain state.
- After HF-PQ3, nodes accept v1 history only if it reproduces `v1_history_root`.

## 7. Liveness rules

- From `HARDFORK_PQ1_TIME + 180 days`, witnesses without PQ signing keys are no longer
  scheduled. If fewer than the minimum number remain, the PQ-ready witnesses with the most
  votes fill the schedule.
- From the same time, approvals from committee members without a PQ (dual-family) owner
  authority do not count towards `committee-account` proposals. Liveness guard: while fewer
  than `min_committee_member_count` members of the committee authority are PQ-ready, every
  approval still counts, so a committee that has not migrated yet can still act.

# Rationale

- **Delays for every account, including ECDSA-only accounts:** this is what defeats the
  Q-day migration race. Accounts that migrate early are safe; the 30-day delay is the reason
  to migrate early.
- **Hard floors:** a captured committee must not be able to shorten them.
- **30 days alone, 48 h with recovery:** a user offline for a week must not lose the account
  to one stolen factor. Until HF-PQ1b, honest owner rotation takes 30 days; this is accepted.
- **Block count condition:** a chain halt otherwise lets a malicious change mature while
  nobody can cancel it.

# Backwards compatibility

Owner and spending-power changes submitted after HF-PQ1 no longer apply immediately.
Wallets and services that rotate keys must handle pending changes. Historical blocks are
unaffected.

# Test cases

- Owner change: pending; effective after 30 d and enough blocks; cancel by owner works;
  cancel by active fails.
- Active, memo, signing key, custom authority, withdraw permission: pending 48 h; same inside
  proposals, counted from execution.
- Simulated halt: time passes without blocks; change not effective until block count
  reached.
- Limits: second pending owner change rejected; fifth other change rejected.
- Anchor: computed root matches an independent implementation; anchor block without PQ
  signature rejected.
- Liveness: witnesses without PQ keys dropped after 180 d; fallback fills the schedule.
  Committee approvals of single-family members dropped once enough members are PQ-ready.

# Reference implementation status

Sections 1 to 5 are implemented in bitshares-core behind the placeholder `HARDFORK_PQ1_TIME`:

- `pq_classify_change` (`graphene/chain/pq_rules.hpp`) decides which operations are delayed:
  owner changes (owner authority, `owner_special_authority`, lowering `owner_change_delay`) by
  `max(30 d, owner_change_delay)`; active authority, `active_special_authority`, `memo_key`,
  witness signing key, `custom_authority_create/update`, `withdraw_permission_create/update`
  by 48 h. An `account_update_operation` that also changes other fields (for example votes)
  is delayed as a whole.
- `database::pq_apply_or_defer` evaluates a delayed operation and charges its fee at
  submission (top level and inside executed proposals), then stores it in
  `pending_authority_change_object` (1.23.x) with a zero fee. `pending_change_fee` is
  therefore the fee of the delayed operation itself; no extra fee is charged (the limits of
  section 3 already bound the number of pending changes per account).
- `database::process_pending_authority_changes` applies due changes in block processing (both
  conditions of section 4), with a full re-evaluation; a change that is no longer valid fails
  without effect. It emits `pending_change_executed_operation` (virtual, op 80) with a
  `success` flag.
- `pending_change_cancel_operation` (op 79) needs the account's owner authority.
- Limits of section 3 and the exemptions of section 5 (special accounts, canary accounts).
- The account extension `owner_change_delay` (at most 365 days, needs the owner authority).
- `signed_by_ecdsa_only` is set from the submitting transaction (true unless it carries a
  post-quantum signature; always true for changes from proposals).
- Database API `get_pending_authority_changes`, CLI wallet `pq_get_pending_changes` and
  `pq_cancel_pending_change`.

Tests: `chain_test` suite `pq_delay_tests`.

Section 7 (liveness rules) is implemented: from `HARDFORK_PQ1_TIME + 180 days`
(`pq_liveness_time()`) only witnesses with a post-quantum signing key of a scheme that is not
disabled are scheduled, the PQ-ready witnesses with the most votes filling the schedule
(liveness guard: with fewer than `min_witness_count` PQ-ready witnesses the vote-based
schedule stays), and approvals of committee members without a dual-family owner authority
do not count for proposals that need the committee account (`pq_counted_approvals`; liveness
guard: with fewer than `min_committee_member_count` PQ-ready members every approval counts). Tests:
`chain_test/pq_sunset_tests`.

Section 6 (history anchor and release checkpoints) is implemented:
- Block header extension `history_anchor` (`pq_history_anchor`): `v1_history_root`,
  `state_hash` and an `extensions` field that must stay empty.
- `state_hash` follows PQ-C-1: nodes hash the state when they apply the first block at or
  after HF-PQ1 (`pq_state_hash` in `dynamic_global_property_object`), and the anchor block
  must carry that value.
- Every node keeps the tree incrementally in `dynamic_global_property_object`:
  `pq_history_frontier` holds one subtree root per set bit of the block count
  (`pq_history_append`). After the anchor block, `pq_v1_history_root` holds the anchored
  root.
- The anchor block is validated against the node's own tree. A replay therefore reproduces
  `v1_history_root` from the v1 history, as required after HF-PQ3.
- Block production adds the anchor. The block's post-quantum witness signatures cover it,
  because `pq_digest` excludes only the signatures themselves.
- Signed release checkpoints: `pq_release_checkpoints` and `pq_block_id_v2`
  (`libraries/protocol/pq_checkpoints.cpp`); `database::add_pq_release_checkpoints` verifies
  the sets and `apply_block` enforces them. Releases compile `libraries/app/pq_release/`
  (`release_keys.json`, `checkpoints.json`; empty until release keys are created) into the
  node; the options `pq-release-key`, `pq-release-threshold` and `pq-release-checkpoints`
  add keys and sets. `programs/pq_release_tool` creates keys, computes v2 block ids, creates,
  signs and verifies sets (release process: `libraries/app/pq_release/README.md`).

Tests: `chain_test/pq_history_anchor_tests`, with roots from an independent implementation
(Python `hashlib.sha3_256`); `chain_test/pq_checkpoint_tests` (threshold, both families,
duplicate and unknown signers, tampering, other chains, conflicting sets, blocks at
checkpoint heights, configuration parsing).

# Copyright

This document is placed in the public domain.
