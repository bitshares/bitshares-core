    BSIP: TBD (PQ-F)
    Title: Requiring post-quantum authorities (HF-PQ2) and the ECDSA sunset (HF-PQ3)
    Authors: pi314x
    Status: Draft
    Type: Protocol
    Created: 2026-12-05
    Discussion: TBD
    Requires: PQ-A, PQ-B, PQ-C, PQ-D, PQ-E
    Hardfork: HF-PQ2, HF-PQ3

# Abstract

HF-PQ2 (target: no later than 2030) makes post-quantum authorities mandatory for new
accounts, authority updates and witnesses. HF-PQ3 (by the end of 2031) stops accepting
secp256k1 ECDSA signatures and ECDH memos. Accounts that never migrate are frozen, not
confiscated. An emergency path activates the sunset early if the ECDSA canary is claimed or
an emergency hardfork is released.

# Motivation

As long as ECDSA can satisfy an authority, a CRQC can take over that account. Migration
only protects an account if ECDSA **alone** can no longer satisfy it (plan §8.5). The end
of 2031 is chosen because all BitShares keys are public, NIST IR 8547 disallows
quantum-vulnerable algorithms after 2035 at the latest, and four years after HF-PQ1 is
enough time to migrate.

# Specification

## 1. HF-PQ2 "require"

From `HARDFORK_PQ2_TIME`:
1. `account_create_operation` and every authority update MUST produce owner, active and
   special authorities that are dual-family (PQ-A §6), or, for the active authority, the
   light profile (PQ-D §9). Authorities in which ECDSA keys alone reach the threshold are
   rejected.
2. New accounts MUST carry a recovery commitment (PQ-D §1).
3. Witnesses MUST have dual-family PQ signing keys (ML-DSA-65 + SLH-DSA-SHA2-128f) to be
   scheduled.
4. New memos MUST use `memo_data_v2` (PQ-E). HTLC v1 hash types can no longer be created.
5. Blinded balances: withdrawal only (no blinded-to-blinded transfers).
6. Existing ECDSA authorities keep working until HF-PQ3.

## 2. HF-PQ3 "sunset"

From `HARDFORK_PQ3_TIME` (no later than 2031-12-31 23:59:59 UTC):
1. Compact ECDSA signatures provide no key. v1 transactions are rejected.
2. Accounts whose authorities cannot be satisfied without ECDSA are **frozen**. Nothing is
   confiscated; balances stay in place.
3. All pending authority changes (PQ-C §3) with `signed_by_ecdsa_only = true` are cancelled.
4. Pending proposals with ECDSA approvals expire.
5. v1 history before the HF-PQ1 anchor is accepted only if it reproduces
   `v1_history_root` (PQ-C §6).
6. ECDH memos can no longer be created. Old memos remain on chain (and readable by a CRQC).
7. Unclaimed genesis balances and address authorities can no longer be claimed. There is
   no separate claim deadline: a claim needs a signature by the ECDSA key behind the
   address, and from the sunset no ECDSA signature provides a key (§2.1). Claiming in time
   is the holder's responsibility; HF-PQ3 is scheduled years in advance, and the emergency
   sunset (§3) can bring it forward. The balances stay in place and are not confiscated.

## 3. Emergency sunset

The steps of section 2 activate early, at a block height `N` blocks after the trigger, when:
- the secp256k1 canary (PQ-B §5) authorises an applied transaction, or
- a pre-audited emergency hardfork release sets an earlier `HARDFORK_PQ3_TIME`.

Frozen accounts are routed to recovery: accounts with a confirmed recovery commitment can
recover (PQ-D §3). Accounts without one stay frozen until the research item of section 4
or a later hardfork offers a path.

## 4. Late recovery for brain-key accounts (research)

A PQ-safe late recovery for ECDSA keys derived from brain keys is a research item: the
owner proves knowledge of the brain-key preimage with a hash-based zero-knowledge proof
(STARK) and installs a dual-family authority after a long delay (e.g. 90 days). It requires
its own BSIP.

# Rationale

- **Freeze, not confiscation:** BitShares does not take balances. A frozen account keeps its
  funds; a future hardfork may offer a safe path out.
- **Cancel ECDSA-only pending changes:** this defeats the last step of a Q-day migration
  race that started before the sunset.
- **Fixed date:** missed migration targets lead to more outreach and fee incentives, not to
  a later sunset.

# Backwards compatibility

This is the intentionally incompatible step. Clients, exchanges and gateways must support v2
transactions and PQ signatures before HF-PQ3. Reference signing libraries for C/C++ (fc),
JavaScript and Python, and `cli_wallet` as a signing daemon, are provided during Phase 4.

# Test cases

- HF-PQ2: ECDSA-only authority update rejected; light profile accepted with a confirmed
  recovery commitment; account creation without a recovery commitment rejected; witness
  without PQ keys not scheduled; memo v1 rejected for new memos.
- HF-PQ3: ECDSA signature provides no key; ECDSA-only account frozen with balance intact;
  pending ECDSA-only changes cancelled; v1 history mismatch with the anchor rejected.
- Emergency: secp256k1 canary claim activates the sunset after N blocks.
- Full mainnet replay before each hardfork.

# Reference implementation status

bitshares-core implements the following behind placeholder times (`HARDFORK_PQ2_TIME` =
2102-01-01, `HARDFORK_PQ3_TIME` = 2103-01-01, in `libraries/chain/hardfork.d/PQ2.hf` and
`PQ3.hf`), with tests in `chain_test/pq_sunset_tests`:

- §1.1: from HF-PQ2, `account_create` and `account_update` reject owner and active
  authorities that are not dual-family (PQ-A §6). Evaluated at submission and again when a
  delayed change (PQ-C) executes.
- §1.3: from the first maintenance after HF-PQ2, only witnesses with a signing key of every
  post-quantum family that still has a non-disabled scheme are scheduled. Liveness guard:
  if no witness qualifies, the vote-based schedule stays (and is logged).
- §1.4: from HF-PQ2, v1 memos (`memo_data`) are rejected in `transfer`,
  `override_transfer`, `withdraw_permission_claim`, `asset_issue` and `htlc_create`, and
  `htlc_create` accepts only SHA-256 and SHA3-256 (HTLC v2) preimage hashes.
- §1.5: blinded transfers are already withdrawal-only from HF-PQ1 (PQ-A §8).
- §2.1: from HF-PQ3, v1 transactions and ECDSA entries of v2 transactions are rejected (the
  same check as the emergency sunset of §3, which the secp256k1 canary triggers).
- §2.2: accounts that cannot sign without ECDSA are frozen as a consequence of §2.1.
- §2.3 and §2.4: in the first block at or after HF-PQ3, pending changes with
  `signed_by_ecdsa_only` are cancelled (`pending_change_executed_operation` with
  `success = false`) and proposals with an ECDSA key approval are removed.
- §2.6: from HF-PQ3, memo keys and memos with an ECDH component are rejected.

- §1.1 light profile and §1.2: from HF-PQ2 new accounts need a recovery commitment
  (PQ-D §1), and an ML-DSA-65-only active authority is accepted under the conditions of
  PQ-D §9.

- §2 and §3, block level: after the ECDSA sunset (HF-PQ3 or the secp256k1 canary), a block
  is valid only if its producer has post-quantum signing keys of schemes that are not
  disabled, and signs with them. The ECDSA witness signature stays in the header format but
  proves nothing on its own. From the next maintenance only witnesses with such keys are
  scheduled, without the `min_witness_count` guard, as long as at least one qualifies.
  Test: `chain_test/pq_sunset_tests/blocks_need_pq_witness_keys_after_sunset`.
- §2.5: the history anchor (PQ-C §6) is checked against the node's own history tree, so a
  replay accepts v1 history only if it reproduces `v1_history_root`.

- §2.7: genesis balance claims are ECDSA-only and stop with §2.1; no deadline is needed.
  Test: `chain_test/pq_sunset_tests/genesis_balances_unclaimable_after_sunset`.

Memo v2 exists for `transfer`,
`override_transfer`, `asset_issue` and `htlc_create`; `withdraw_permission_claim` has no
extension point and carries no memo after HF-PQ2.

# Copyright

This document is placed in the public domain.
