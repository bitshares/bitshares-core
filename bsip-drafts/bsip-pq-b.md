    BSIP: TBD (PQ-B)
    Title: Crypto-agility: disabled schemes, hard limits, fee caps and canaries
    Authors: pi314x
    Status: Draft
    Type: Protocol
    Created: 2026-12-05
    Discussion: TBD
    Requires: PQ-A
    Hardfork: HF-PQ1

# Abstract

This BSIP lets the network switch off a broken signature scheme within days, without
letting a captured governance majority switch off the one family an attacker cannot break.
It adds the chain parameter `disabled_pq_schemes`, consensus-enforced hard limits on its use,
a fast path for disabling, caps on PQ signature fees, and publicly generated **canary keys**
whose use automatically disables the scheme they belong to.

# Motivation

AI-assisted cryptanalysis can turn a theoretical result into a practical attack with little
warning. A normal committee proposal plus a hardfork takes weeks. At the same time, a
mechanism that disables schemes is itself an attack vector: a captured committee and witness
set could disable the hash-based family and leave every account protected only by a broken
lattice scheme.

# Specification

## 1. `disabled_pq_schemes`

- New chain parameter (in `chain_parameters` extensions): a set of PQ scheme ids (PQ-A §1).
- A `pq_signature` whose scheme is in the set provides no key. It still counts as a
  signature for the "unnecessary signature" check, so transactions signed before the
  disable fail cleanly instead of being misread.
- ECDSA is not part of this set. Its emergency disable is the sunset of PQ-F (activated by
  schedule, emergency hardfork or the ECDSA canary below).

## 2. Hard limits (consensus, not changeable by parameter)

1. At most one **family** (lattice or hash-based) may contain disabled schemes at a time.
   A proposal that would violate this is rejected when it is created and again when it
   executes.
2. Hash-based schemes can be added to the set **only** by a hardfork or by a canary proof
   (section 5). A committee proposal that adds a hash-based id is invalid.
3. Removing a scheme from the set (re-enabling) uses the normal committee procedure with the
   normal review period. It never uses the fast path.

## 3. Fast path for disabling

A committee proposal whose only effect is to **add lattice scheme ids** to
`disabled_pq_schemes` gets a review period of 24 h (plan §13 Q3) instead of
`committee_proposal_review_period`, if and only if, when it executes, it is approved by
**≥ 2/3 of the active witnesses and ≥ 2/3 of the active committee members**. Otherwise the
normal review period applies.

## 4. Behaviour while a scheme is disabled

- Dual-family authorities keep working with the remaining family, because the dual-family
  rule (PQ-A §6) makes the threshold reachable only with both families; the authority check
  therefore switches to "remaining family alone suffices" for accounts that have lost one
  family through a disable.
- For such accounts, **all value-moving operations** (transfers, order creation, HTLC
  creation, withdrawals, proposals containing any of those, and the operations listed in
  PQ-C §2) are delayed by a chain-wide 72 h, cancellable by the owner. No price- or
  value-based accounting is involved.
- Single-family PQ accounts whose only family is disabled are frozen until they recover
  (PQ-D, from HF-PQ1b) or until a hardfork resolves the situation.
- Witnesses with a dual signing key sign with the remaining family.

## 5. Canaries

### 5.1 Canary keys

For each accepted scheme, a canary public key with no known private key is fixed in the
protocol. All are derived from one published seed `S` (fixed in the HF-PQ1 release, for
the procedure is decided in plan §13 Q7: the hash of a Bitcoin block whose height is
announced in advance):

- **ML-DSA and SLH-DSA:** `pk = SHAKE256("BTS-PQ-CANARY/" ‖ scheme_name ‖ "/" ‖ S)` truncated
  to the scheme's public-key size, with `scheme_name` as in FIPS 204/205 (e.g.
  `ML-DSA-65`, `SLH-DSA-SHA2-128s`). Every byte string of that length is a well-formed
  public key.
- **secp256k1 ECDSA:** the first `x = SHA-256("BTS-PQ-CANARY/secp256k1/" ‖ S ‖ "/" ‖
  decimal(counter))`, counter = 0, 1, …, that is the x-coordinate of a curve point; the key
  is the point with even y (compressed prefix `0x02`).

### 5.2 Canary accounts

Each canary is an ordinary account (`canary-mldsa65`, `canary-mldsa87`,
`canary-slhdsa128s`, `canary-slhdsa128f`, `canary-slhdsa192s`, `canary-slhdsa256s`,
`canary-secp256k1`) created by the hardfork, whose owner and active authority is the single
canary key with threshold 1. The bounty is the account balance, funded from the reserve pool
or a worker proposal. Canary accounts are exempt from the delays of PQ-C and PQ-D and from
the dual-family rule.

### 5.3 Automatic disable

When an applied transaction is authorised by a canary key, the chain:
- adds the scheme to `disabled_pq_schemes` after `N` = 100 blocks (plan §13 Q7), or, for
  the secp256k1 canary, activates the emergency ECDSA sunset (PQ-F §3) after `N` blocks;
- emits a virtual operation `canary_triggered_operation { scheme, trx_id }`;
- still enforces the hard limits of section 2. If a canary of the second family falls while
  the first family is already disabled, all value-moving operations are frozen and only a
  hardfork can proceed.

The transaction signature covers the recipient, so a relay cannot front-run the claim.

## 6. Fee caps

- `pq_signature_fee(scheme)` (PQ-A §7) is capped in consensus at
  `K × transfer_operation fee` per signature, with `K` = 10 (plan §13 Q9).
- A fee schedule update that exceeds the cap is rejected.

## 7. Contingency hardforks

Hardfork code for each contingency (lattice break, hash break, ECDSA break before the
sunset) is merged, tested and audited in advance, behind hardfork times that are not yet
set. Activating one requires only a release that sets the time.

# Rationale

- **Hash-based family protected from votes:** hash functions are the most conservative
  assumption. Disabling them by vote is the attack a captured governance would choose.
- **Canaries are evidence, not a decision:** a valid signature under a key with no known
  secret proves a break or a verifier bug. Both are emergencies, so a false alarm that
  matters is impossible. A verifier bug would need to exist in both independent
  implementations (PQ-A §3).
- **Cryptographic review needed:** an ML-DSA canary built from random bytes very likely has
  no short secret key at all. Phase 0 must confirm with cryptographers that forging for such
  a key is at least as hard as for a real key.
- **Limitation:** an attacker may never claim a canary. Canaries add a signal; they do not
  replace dual-family authorities.

# Backwards compatibility

New parameter, new accounts and new proposal validation rules, all after HF-PQ1. No effect
on historical blocks.

# Test cases

- Canary key derivation KATs for all seven canaries (bitshares-fc `pq_tests`).
- Proposal adding a hash-based id: rejected. Adding a lattice id with 2/3 + 2/3 approvals:
  executes after 24 h. With fewer approvals: normal review period.
- Two families at once: rejected.
- Disabled scheme: signature provides no key; dual account works with the other family, and
  its transfers are delayed 72 h.
- Canary claim: scheme disabled after N blocks; virtual operation emitted; second-family
  canary causes the freeze.
- Fee schedule above the cap: rejected.

# Reference implementation status

Implemented in bitshares-core behind the placeholder `HARDFORK_PQ1_TIME`:

- Section 2, rules 1 and 2 (`pq_chain_options::validate`, `validate_pq_options_change`).
- Section 3: `is_pq_fast_path_disable` and `has_pq_fast_path_approvals`
  (`graphene/chain/pq_rules.hpp`). Proposals created with the shorter review period carry
  `proposal_object::pq_fast_path`; at expiration a proposal without the approvals, or that is
  no longer a pure lattice disable, has its expiration moved to the end of the normal review
  period. The parameters still apply at the next maintenance, as for every committee
  parameter change.
- Section 5: canary keys (`pq_canaries()`, derived with `fc::pq::canary_public_key` and
  `fc::pq::ecdsa_canary_public_key` from the placeholder seed `pq_canary_seed`), canary
  accounts (created at the last maintenance before HF-PQ1; a taken name gets a `-N` suffix),
  detection through the required authorities of applied operations (also inside executed
  proposals; independent of signature checking, so replay gives the same result),
  `canary_triggered_operation` (virtual, op 78), the effect after `pq_canary_delay_blocks`
  (100, placeholder), and the freeze of value-moving operations (`is_value_moving_operation`)
  while both families are disabled. Schemes of fallen canaries stay disabled: they are
  re-applied after every committee parameter change.
- Section 6: the fee cap, enforced in `chain_parameters::validate`.

Witnesses with dual signing keys sign blocks with the remaining family while one family is
disabled (keys of disabled schemes are not required, PQ-A section 5).

- Section 4:
  - "Remaining family alone suffices": `pq_remaining_family_authority` removes the keys of
    disabled schemes from a dual-family authority and lowers its threshold by their weight.
    The disabled family still cannot reach the lowered threshold alone, because its weight
    and the threshold drop by the same amount, so the remaining family stays necessary.
    Only keys directly in the authority count; account authorities keep their weight. Signature checking for transactions, proposals and the database API
    (`verify_authority`, `verify_account_authority`, `get_potential_signatures`) goes
    through `pq_authority_view`, which applies the rule. Signatures of disabled schemes
    stay invalid.
  - Accounts that lost a family (`pq_account_lost_family`): value-moving operations are
    delayed by `pq_family_loss_delay` (72 h). They use the pending-operation mechanism of
    PQ-C and count as vault operations (PQ-D section 8), so the owner can cancel them.
    Operations inside proposals are delayed when the proposal executes. PQ-C section 2
    changes take at least 72 h.
  - Single-family accounts whose owner and active authorities both need keys of disabled
    schemes (`pq_account_frozen_by_disable`) are frozen. Only `account_recovery` and
    `recovery_withdraw` stay allowed. Canary accounts are exempt, so claims of a fallen
    canary still change nothing.

Tests: `chain_test` suites `pq_governance_tests`, `pq_protocol_tests` and
`pq_family_loss_tests`.

# Copyright

This document is placed in the public domain.
