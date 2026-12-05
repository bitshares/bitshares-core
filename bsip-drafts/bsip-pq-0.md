    BSIP: TBD (PQ-0)
    Title: Post-quantum migration: threat model, principles and roadmap
    Authors: pi314x
    Status: Draft
    Type: Informational
    Created: 2026-12-05
    Discussion: TBD
    Worker: TBD (Phase 0 worker proposal)

# Abstract

BitShares relies on secp256k1 ECDSA for every authority, on ECDH for memos, on Pedersen
commitments for confidential transfers and on 160-bit hashes for block and transaction
ids. A cryptographically relevant quantum computer (CRQC) would break all of the public-key
parts, and every BitShares public key is already public. This informational BSIP states the
threat model, the security target, the design principles and the roadmap for moving
BitShares to NIST-standardised post-quantum cryptography. The concrete protocol changes are
specified in PQ-A to PQ-F.

# Motivation

- **Certain threat:** Shor's algorithm breaks ECDSA and ECDH. NIST IR 8547 (initial public
  draft) disallows all quantum-vulnerable public-key algorithms after 2035 and deprecates
  112-bit ones after 2030. BitShares keys are all public, so the chain is maximally exposed
  on the day a CRQC appears.
- **Faster cryptanalysis:** AI-assisted research (for example the theoretical quantum
  algorithm against structured lattices published in late 2026, judged far from practical by
  the CIRG) shows that results can arrive with little warning. The design therefore assumes
  that any single mathematical assumption may fall.
- **Faster exploitation:** AI tools shorten the time from bug disclosure to exploit and make
  phishing cheaper. Implementation quality and user protection matter as much as the
  algorithms.

# Security target

No single point of failure:
1. A broken algorithm (one PQ family or one hash function) never allows theft or a consensus
   takeover.
2. A stolen secret (one seed or device) allows changes to keys and authorities only after a
   delay during which they can be cancelled; protected accounts end up frozen, not stolen.
   Liquid funds that an active key can spend are protected only in vault accounts (PQ-D).
3. A captured governance majority cannot disable the hash-based family or bypass account
   delays.

The ECDSA exit has priority. Wherever defending against a break of a PQ family competes with
getting off ECDSA for time or developers, the ECDSA exit wins.

# Threat model

| Attacker capability | Countermeasure | Specified in |
|---|---|---|
| Builds a CRQC (Shor) | ECDSA / ECDH sunset; PQ schemes only | PQ-A, PQ-F |
| Breaks one PQ family | Dual-family signatures (ML-DSA **and** SLH-DSA); scheme disabling | PQ-A, PQ-B |
| Breaks one hash function | SHA-2 and SHA-3 used in separate places; double-hash recovery commitments | PQ-A, PQ-D |
| Steals an owner key | Delayed owner changes, hidden recovery key | PQ-C, PQ-D |
| Steals the recovery key | Delayed, contestable recovery; dispute freeze | PQ-D |
| Finds an implementation bug | Two pinned verifiers, fuzzing, sanitizers, audits | PQ-A, plan §7 |
| Inserts a backdoor | Two-reviewer rule, reproducible and threshold-signed releases | plan §7.3 |
| Forges history with broken legacy keys | PQ-signed history anchor, checkpoints | PQ-C |
| Records memos to decrypt later | Hybrid KEM (ECDH + ML-KEM-1024, + HQC once standardised) | PQ-E |

# Design principles

1. Diverse hardness assumptions: lattices and hash functions for every authority that
   controls funds or consensus.
2. Hash-based root of trust: recovery keys rely on hash functions only and stay hidden
   behind a commitment until used.
3. Higher margins (NIST category 3 or 5) for long-lived keys.
4. Crypto-agility: every key and signature names its scheme; any scheme can be disabled.
5. Time as a security layer: critical changes take effect only after a vetoable delay.
6. Assume the implementation is attacked: verified code, N-version verification, fuzzing,
   audits.
7. Assume contributors can be deceived: two human reviewers for crypto and consensus code.
8. Minimise long-lived secrets on chain.
9. One factor leads at worst to a freeze.
10. Small steps under a complexity budget: a minimal first hardfork.
11. Detect, don't just hope: canaries prove a break and disable the scheme automatically.

# Algorithm profile

| Use | Scheme(s) | Standard |
|---|---|---|
| Owner authority | ML-DSA-87 **and** SLH-DSA-SHA2-192s | FIPS 204, FIPS 205 |
| Active authority (default) | ML-DSA-65 **and** SLH-DSA-SHA2-128s | FIPS 204, FIPS 205 |
| Active authority, light profile | ML-DSA-65 only, with recovery commitment and dual owner | FIPS 204 |
| Witness block signing, P2P identity | ML-DSA-65 **and** SLH-DSA-SHA2-128f | FIPS 204, FIPS 205 |
| Recovery key | SLH-DSA-SHAKE-256s behind a double-hash commitment | FIPS 205 |
| Key encapsulation | secp256k1-ECDH (until sunset) + ML-KEM-1024 + HQC-128 (once standardised) | FIPS 203, SP 800-227, SP 800-56C |
| Hashes in new formats | SHA-256, SHA3-256 (≥ 256 bits) | FIPS 180-4, FIPS 202 |
| Symmetric encryption | AES-256-GCM | FIPS 197, SP 800-38D |

Excluded: stateful hash-based signatures (SP 800-208, LMS / XMSS), because state reuse after
a backup restore breaks the key.

# Roadmap

| Phase | Target | Hardfork | Content | BSIP |
|---|---|---|---|---|
| 0 Preparation | Q1–Q2 2027 | — | BSIPs, funding, benchmarks, source verification | PQ-0 |
| 1 fc crypto layer | Q2–Q4 2027 | — | `fc::pq`, dual verification, KATs, fuzzing, audit | — |
| 2 Non-consensus | Q4 2027–Q1 2028 | — | Wallet PQ keys, recovery key generation, API, P2P hybrid KEM | — |
| 3 HF-PQ1 | H2 2028 | yes | PQ keys and v2 formats, agility, canaries, delays, history anchor | PQ-A, PQ-B, PQ-C |
| 3b HF-PQ1b | ≤ 12 months after HF-PQ1 | yes | Recovery, contest, guardians, sentinels, vault, light profile, memo v2, HTLC v2 | PQ-D, PQ-E |
| 4 Migration | HF-PQ1 to 2030 | — | Witnesses and committee first, then everyone | — |
| 5 HF-PQ2 | ≤ 2030 | yes | PQ authorities required | PQ-F |
| 6 HF-PQ3 | by end of 2031 | yes | ECDSA / ECDH sunset | PQ-F |

Estimated effort: about 60–95 person-months plus two external audits per hardfork (plan
§9.2). With three developers starting in Q1 2027, HF-PQ1 is expected between Q3 2028 and
Q1 2029.

Decision gates:
- **G0** (end of Phase 0): re-check the CIRG / NIST assessment of the lattice result; verify
  all secondary sources of plan §2.3; confirm the vendored implementations.
- **G1** (mid-2027): HF-PQ1 funded with at least two to three developers, otherwise the 2031
  sunset is at risk.

# Rationale

A single large hardfork would take too long and be too hard to audit. The split keeps the
first hardfork (HF-PQ1) to what the ECDSA exit needs, and moves the more complex
account-security state machine to HF-PQ1b. The detailed reasoning, including six adversarial
review rounds, is in `POST_QUANTUM_MIGRATION.md` and `POST_QUANTUM_REVIEWS.md`.

# Backwards compatibility

This BSIP changes nothing by itself. The protocol BSIPs keep historical blocks valid and
keep existing JSON APIs readable; new fields are additive.

# Residual risks

See plan §12: simultaneous break of lattices and the hash functions in use, governance
capture, loss of the recovery key together with a stolen owner key, throughput cost,
dispute-freeze griefing, stolen active keys on non-vault accounts, same-device compromise,
silent cryptanalysis, old ECDH memos, and above all delivery risk.

# Copyright

This document is placed in the public domain.
