    BSIP: TBD (PQ-D)
    Title: Account security: recovery, contest, guardians, sentinels, vault and light profile
    Authors: pi314x
    Status: Draft
    Type: Protocol
    Created: 2026-12-05
    Discussion: TBD
    Requires: PQ-A, PQ-B, PQ-C
    Hardfork: HF-PQ1b

# Abstract

This BSIP adds an account-security state machine that ensures a single stolen factor
leads at worst to a freeze, never to theft of authority or vault funds. Accounts may commit
to a hidden, hash-based **recovery key**. A recovery can be **contested** by the owner,
which leads to a **dispute freeze** that optional **guardians** can resolve. **Sentinels**
can cancel pending changes or freeze an account. **Vault accounts** delay every operation
their active authority authorises. The **light profile** allows ML-DSA-only active
authorities for hot accounts, under conditions.

# Motivation

Dual-family signatures protect against cryptanalysis, not against device compromise or
phishing. The delays of PQ-C stop instant takeovers, but without a second factor an honest
owner can only wait 30 days, and a stolen active key can still spend liquid funds. The
recovery key relies only on hash functions and is invisible until used, so it cannot be
attacked in advance.

# Specification

## 1. Recovery commitment

- Account extension `recovery_commitment`: 64 bytes,
  `SHA-256(pk ‖ salt) ‖ SHA3-256(pk ‖ salt)`, where `pk` is an **SLH-DSA-SHAKE-256s** public
  key and `salt` is 32 random bytes.
- The recovery key MUST be generated from its own seed, never from the wallet master seed,
  and SHOULD be generated and stored offline.
- Setting or changing the commitment is an owner change (PQ-C §1, 30 days).
- **Registrar backdoor protection:** a commitment set in `account_create_operation` is
  **inactive** until `recovery_commitment_confirm_operation`, signed by the account's own
  dual-family owner authority, confirms it. Wallets show accounts with an unconfirmed
  commitment as "unconfirmed".

## 2. Owner change with recovery co-signature

A pending owner change that is additionally signed by the recovery key (revealing `pk` and
`salt`) takes effect after **48 hours** instead of `owner_change_delay`. The recovery key is
then spent (section 6).

## 3. Recovery

- `account_recovery_operation { account, recovery_pk, salt, new_owner, new_active,
  extensions }`, signed by the recovery key. It is valid only if the commitment matches and
  is confirmed.
- On application the account is **frozen at once**: no transfers, no authority changes, no
  order creation, no proposals.
- New authorities take effect after `recovery_delay`, at least **14 days** (hard floor;
  halt-safe as in PQ-C §4).

## 4. Contest and dispute freeze

- During `recovery_delay` the **current** owner authority (dual-family) can submit
  `recovery_contest_operation`. The account enters a **dispute freeze**: nobody can move
  funds or change authorities.
- The freeze ends when
  - the recovering side withdraws (`recovery_withdraw_operation`, signed by the recovery
    key): the old owner keeps the account, the recovery key is spent; or
  - the owner withdraws the contest: the recovery completes immediately; or
  - the account's **guardians** decide (section 5).
- Without guardians the freeze lasts until one side withdraws.

## 5. Guardians

- Account extension `guardians { threshold, accounts[] }` (m of n, n ≤ 10), set
  through an owner change.
- Guardian accounts must themselves have dual-family owner authorities.
- `dispute_resolve_operation { account, outcome: keep_owner | accept_recovery }` takes effect
  when `threshold` guardians have approved the same outcome.
- Guardians can **only** decide a dispute. They cannot start a recovery, change authorities
  or move funds.

## 6. Spent recovery keys

After a recovery key has been revealed (co-signature, recovery or withdrawal), the
commitment is cleared. A new commitment is set through an owner change, which then takes
the full `owner_change_delay`, because no unspent recovery key exists to co-sign it.

## 7. Sentinels

- Account extension `sentinels[]`: key commitments or accounts, set through an owner change.
- A sentinel can submit `sentinel_cancel_operation` (cancel one pending change) or
  `sentinel_freeze_operation` (freeze the account).
- Limits (plan §13 Q8): each sentinel may freeze at most twice per 30 days; a
  sentinel freeze expires after 7 days unless the owner or the recovery key confirms it;
  the owner can remove a sentinel, effective after 48 hours.
- Sentinels can never move funds or change authorities.

## 8. Vault accounts

- Account flag `vault { delay }`, `delay ≥ 48 h`, set through an owner change; removing it is
  an owner change.
- **Every** operation authorised by a vault account's active authority (transfers, orders,
  HTLCs, proposals, custom authorities, withdraw permissions, ...) becomes a pending change
  that executes after `delay`. The owner, the recovery key or a sentinel can cancel it.
- No value limits and no price-based accounting.

## 9. Light profile

An active authority may be **ML-DSA-65 only** (instead of dual-family) if, and only if:
- the account has a **confirmed** recovery commitment, and
- its owner authority is dual-family.

There is no chain-enforced spending limit; large balances belong in a vault account.
**Password-derived keys:** the chain cannot tell how a key was created. Reference wallets
MUST NOT derive PQ keys from a password, except for the light profile, and then only with:
- Argon2id (RFC 9106) with at least 256 MiB memory and 3 iterations (default 1 GiB, 3
  iterations, 4 lanes);
- salt `"BTS-PQ-LIGHT/v1/" ‖ account_name`;
- an estimated password entropy of at least 80 bits.

## 10. Formal model

Before HF-PQ1b is scheduled, the state machine of sections 2–8 MUST be specified in TLA+ (or
a comparable tool) and checked for at least:
- one factor (owner, active, recovery, sentinel, guardian set) never moves vault funds or
  changes authorities on its own;
- every freeze can be resolved by the legitimate holder of two factors;
- no reachable state lets a pending change execute while a freeze is active.

Property-based tests are derived from the model.

# Rationale

- **Freeze instead of theft:** if exactly one of owner key and recovery key is stolen, the
  attacker can at most freeze the account. A freeze can be resolved; theft cannot be
  undone.
- **Double hash:** the commitment stays secure unless both SHA-256 and SHA3-256 lose
  preimage resistance. SHAKE-256 inside the key differs from the SHA-2 SLH-DSA variant used
  in owner authorities.
- **Vault instead of limits:** revision 5 of the plan used DEX-aware value limits; they
  needed price feeds inside authority logic and had many edge cases. Delaying everything in
  a separate account gives the same protection with simpler rules.

# Backwards compatibility

All features are opt-in per account, except that the confirmation rule applies to any
commitment set at creation. No change to historical blocks.

# Test cases

- Commitment: matching and non-matching `pk` / `salt`; unconfirmed commitment unusable.
- Co-signed owner change: effective after 48 h; recovery key spent.
- Recovery: freeze immediate; authorities after 14 d; contest → dispute freeze; each exit
  path; guardian threshold reached and not reached.
- Sentinel: cancel; freeze; limits; expiry; removal delay.
- Vault: every operation type delayed; cancellation by owner, recovery key and sentinel.
- Light profile: ML-DSA-only active rejected without confirmed commitment or with a
  single-family owner.
- Model-checker traces replayed as unit tests.

# Reference implementation status

- `fc::pq::recovery_commitment` (section 1) and SLH-DSA-SHAKE-256s keys are implemented in
  bitshares-fc.
- Argon2id derivation, password-entropy estimate and parameter floors (section 9) are
  implemented as `fc::pq::light_profile_master_seed` and tested against the RFC 9106
  vector.
- The wallet can generate a recovery key and its commitment without storing it
  (`pq_generate_recovery_key`, Phase 2).
- bitshares-core (gated by HF-PQ1 until HF-PQ1b is scheduled): section 1 (extension
  `recovery_commitment` of `account_create_operation`, unconfirmed, and of
  `account_update_operation`, an owner change that is confirmed when applied; all zero
  clears it; `recovery_commitment_confirm_operation`, op 82, needs the account's own
  dual-family owner) and section 9 (from HF-PQ2 an active authority of ML-DSA-65 keys only is
  accepted with a confirmed commitment and a dual-family owner). CLI wallet
  `pq_set_recovery_commitment`, `pq_confirm_recovery_commitment`. Tests:
  `chain_test/pq_recovery_tests`.
- bitshares-core, sections 3, 4 and 6: `account_recovery_operation`
  (op 83, fee paid by `fee_paying_account`; the recovery key is checked as an additional
  authority, its key commitment, so the SLH-DSA-SHAKE-256s signature goes into the v2
  signature list), `recovery_contest_operation` (op 84, current dual-family owner; with
  `withdraw_contest` the recovery completes at once), `recovery_withdraw_operation` (op 85,
  recovery key), virtual `recovery_completed_operation` (op 86). A pending recovery is a
  `pq_recovery_object`; while it exists the account is frozen (no operation that needs its
  active or owner authority, except the contest; its pending changes do not execute). An
  uncontested recovery completes after 14 days (halt-safe), and an accepted recovery
  cancels the account's pending changes. Every exit clears the commitment. CLI wallet
  `pq_recover_account`, `pq_withdraw_recovery`, `pq_contest_recovery`. Tests:
  `chain_test/pq_recovery_tests`, `cli_test/cli_pq_recovery`.
- bitshares-core, section 5: extension `guardians { threshold, accounts }` of
  `account_update_operation` (an owner change; at most 10 guardians, each with a dual-family
  owner authority when set and when voting; no accounts and threshold 0 clear it) and
  `dispute_resolve_operation` (op 87, the guardian's active authority; only while the
  recovery is contested). Each guardian has one vote and may change it; the dispute ends
  when `threshold` current guardians have voted for the same outcome. CLI wallet
  `pq_set_guardians`, `pq_resolve_dispute`.
- bitshares-core, sections 2 and 8 (recovery-key part): `pending_change_recovery_operation`
  (op 88, signed by the recovery key). With `cancel = false` it co-signs a pending owner
  change, which then takes effect 48 hours after its submission (halt-safe); with
  `cancel = true` it cancels any pending change. The recovery key is spent either way; not
  allowed while a recovery is pending.
- bitshares-core, section 7: extension `sentinels` of `account_update_operation` (accounts,
  at most 10; adding is an owner change, removing only takes 48 hours),
  `sentinel_cancel_operation` (op 89; a sentinel cannot cancel a change of the sentinels, so
  that the owner can always remove one), `sentinel_freeze_operation` (op 90; 7 days, at most
  twice per sentinel per 30 days) and `sentinel_freeze_confirm_operation` (op 91, dual-family
  owner: confirm, so the freeze does not expire, or lift a confirmed freeze). An accepted
  recovery ends confirmed freezes. Interpretation of the open points: sentinels are accounts
  (an account with a single key serves as a key sentinel); "confirmed by the recovery key"
  is starting a recovery, whose freeze takes over.
- bitshares-core, section 8: extension `vault_delay` of `account_update_operation` (0 or
  48 hours to 365 days; every change is an owner change). Every operation that needs a vault
  account's active authority, top-level or proposed, becomes a pending change that executes
  after the delay (at most 64 at a time, fee paid at submission); authority changes of a
  vault wait at least the vault delay. The operations that protect accounts (sentinel,
  guardian and recovery-key operations) are not delayed. Cancellation by the owner
  (`pending_change_cancel_operation`), a sentinel or the recovery key.
- CLI wallet: `pq_recovery_key_pending_change`, `pq_set_sentinels`, `pq_sentinel_cancel`,
  `pq_sentinel_freeze`, `pq_confirm_sentinel_freeze`, `pq_set_vault`. Tests:
  `chain_test/pq_account_security_tests`.
- Section 10: an explicit-state model of sections 2–8 with properties P1–P3 (one stolen
  factor never changes authorities or moves vault funds; every freeze can be resolved by the
  legitimate holder; nothing executes while frozen) in
  `formal/pq_account_security/model_check.py`, and the same model in TLA+
  (`formal/pq_account_security/PQAccountSecurity.tla`), checked with TLC; CI runs both and
  requires them to find the same number of states. 96 random walks of the model (12
  configurations) are exported to `tests/tests/pq_model_traces.hxx` and replayed on the chain
  by `chain_test/pq_model_trace_tests`, comparing the projected chain state with the model's
  after every step; CI checks that the exported traces match the model. The replay found
  that the model allowed two pending owner changes (one per author), while section 3 of
  PQ-C allows one per account; the model now has the limit, and P1–P3 still hold.

# Copyright

This document is placed in the public domain.
