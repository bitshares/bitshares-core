# BitShares Post-Quantum Migration Plan: Review Log

Adversarial reviews of `POST_QUANTUM_MIGRATION.md`. Section references (§) point to the
plan. References in older rounds point to the numbering at that time; section 6 was
renumbered in revision 6.

## Round 1 (revision 2)

The first draft was challenged point by point. Findings and resolutions:

| # | Challenge | Verdict | Change |
|---|---|---|---|
| 1 | The recovery key was an un-cancellable root of trust, so phishing that **one** offline seed meant guaranteed theft, contradicting the "no single point of failure" goal. | Valid | Recovery is delayed and can be contested; contest → dispute freeze; optional guardians; seed-phishing guidance (§6.2). |
| 2 | N-version verification with the system OpenSSL brings back version drift (a chain-split risk), and "stop producing blocks on disagreement" turns one crafted input into a chain halt. | Valid | Both implementations vendored and pinned; "valid only if both accept", deterministic on every node; no halting (§7.1). |
| 3 | A captured committee and witness set could disable SLH-DSA via the fast path and then use a private lattice break. | Valid | At most one family disabled at a time; hash-based family only by hardfork (§6.3). |
| 4 | Light-profile accounts (ML-DSA only) would have **no** usable key if ML-DSA were disabled. | Valid | A recovery commitment is mandatory for the light profile (§4.1). |
| 5 | Signatures are inside `merkle_digest()`, so 10+ kB per transaction would be stored forever by every node. 8 MB blocks mean ~85 TB/year worst case. | Valid | Segregated, prunable signatures; block size raised in steps; honest cost figures (§6.4, §7.4). |
| 6 | HQC-256 adds ~20 kB to every memo for little gain next to ML-KEM-1024. | Valid | HQC-128 (§4.2). |
| 7 | SLH-DSA verification is expensive, which invites DoS with invalid signatures. | Valid | Verification order, peer scoring, per-signature fees (§6.7). |
| 8 | Scope: one huge hardfork in 2028 with a volunteer-sized team is likely to slip, which would leave ECDSA, the *actual* near-term threat, in place for longer. | Valid, most important | Split into a minimal HF-PQ1 (ECDSA exit) and HF-PQ1b; resourcing and go/no-go gates (§9); delivery risk tracked as gate G1 (§12). |
| 9 | The plan assumed PQ hardware wallets and production-ready verified libraries exist. | Partly valid | Both are explicit Phase 0 checks with fallbacks (§4.1, §7.1). |
| 10 | Dual signatures for active keys could be overkill, since a lattice break would most likely become public first. | Rejected | An AI-assisted break may be found and used privately. Dual stays the default; the light profile with limits is the escape valve. |
| 11 | Blinded transfers were left enabled until HF-PQ2, adding exposure for no benefit. | Valid | No new blinding from HF-PQ1 (§9). |
| 12 | Pending proposals with ECDSA approvals at the sunset were not covered. | Valid | They expire at HF-PQ3 (§9). |

## Round 2 (revision 3)

Revision 2 was challenged again, this time looking for what round 1 missed:

| # | Challenge | Verdict | Change |
|---|---|---|---|
| 1 | "One factor → freeze, never theft" was false. A stolen active key can still spend liquid funds immediately, and an owner change after 7 days needed only one factor if the user was offline. | Valid | Goal restated precisely (§1); owner change alone needs 30 d, or 48 h with a recovery co-signature; sentinels (§6.2). |
| 2 | The active authority can replace itself with only the active key (`account_update` without owner), so a thief locks the user out immediately. | Valid (confirmed in code) | Active-authority, memo-key and signing-key changes delayed 48 h, cancellable (§6.2 rule 2). |
| 3 | Vault / spending limits could be bypassed by trading into the thief's own off-market DEX orders. | Valid | DEX-aware outflow accounting (§6.2 rule 6). |
| 4 | Password-derived keys (reference UI login) can be guessed offline; AI makes guessing cheaper. Quantum resistance doesn't help weak secrets. | Valid | Password-derived PQ keys forbidden, or Argon2id with an entropy minimum and the light profile only (§6.12). |
| 5 | The key-derivation section was lost in the revision 1 rewrite; nothing said that the recovery seed must be independent. | Valid | §6.12 restored; independent recovery seed. |
| 6 | Breaks were only detected by people watching. A private (AI-found) break could be used for weeks before governance reacts. | Valid | Cryptanalysis canaries with automatic scheme disable (§6.14). |
| 7 | Optimised assembly paths can behave differently on x86-64 and ARM64, so a split along hardware lines is possible. | Valid | Portable C path in consensus, or proven cross-architecture equivalence (§7.1). |
| 8 | The history anchor in HF-PQ1b could arrive too late if a CRQC appears early. | Valid | Moved to HF-PQ1 (§6.5, §9). |
| 9 | An authority with `{ecdsa: 1, pq: 1}` and threshold 1 would count as migrated, although Shor still breaks it. | Valid | Precise definition of "migrated"; wallets replace keys; KPIs with targets (§8.5). |
| 10 | Exchanges and libraries may not integrate, and could delist instead. | Valid | Ecosystem programme, reference libraries, test vectors, signing daemon (§8.4). |
| 11 | Dual signatures were presented as protection against key theft. | Valid | Clarified: they protect against cryptanalysis only; owner and active keys on separate devices (§4.1). |
| 12 | AI shortens the time from disclosure to exploit, but witness upgrade speed was not addressed. | Valid | 24 h emergency-upgrade commitment (§8.1). |
| 13 | The 30-day owner delay is unusable for honest key rotation. | Rejected | Honest rotation uses the 48 h path with the recovery key, or simply waits; security wins over convenience for owner keys. |
| 14 | Guardians might be able to act on their own. | Clarified | Guardians can only decide disputes (§6.2 rule 4). |

## Round 3 (revision 4)

Revision 3 was challenged a third time, focusing on BitShares-specific operations and on
the mechanisms revision 3 added:

| # | Challenge | Verdict | Change |
|---|---|---|---|
| 1 | `account_create` is signed only by the registrar (confirmed in code). A malicious faucet could plant its own recovery commitment and later take the account; the recovery key would become a backdoor. | Valid, critical | Recovery commitments stay inactive until the account confirms them with its own owner authority; wallets verify on chain (§6.2 rule 9). |
| 2 | Custom authorities (BSIP 40), withdraw permissions, special authorities and proposals bypassed the delays and vault limits. | Valid (confirmed in code) | All operations that grant spending power are delayed; proposals are delayed at execution; outflows through them count towards vault limits (§6.2 rules 2, 6). |
| 3 | A captured committee could lower the delays or set prohibitive PQ fees. | Valid | Delays are hard floors in consensus; PQ fees are capped relative to ECDSA (§6.2, §6.3). |
| 4 | Checking "every satisfying path needs both families" by listing subsets takes exponential time, so it can be used for DoS. | Valid | Linear rule `W_lattice < threshold ∧ W_hash < threshold`, recursive (§4.1). |
| 5 | Canary claims could be front-run by copying the signature. | Valid | The signature binds the claimant account and chain id (§6.14). |
| 6 | Whether an ML-DSA canary key is as hard to forge as a real key is unproven. | Valid (open) | Cryptographic review in Phase 0 (§6.14). |
| 7 | The plan fell back into scope creep: HF-PQ1 had grown to include the whole recovery / guardian / sentinel state machine, contradicting round-1 fix #8. | Valid | HF-PQ1 trimmed again to signatures, agility, canaries, anchor and simple delays; the account-security state machine moves to HF-PQ1b (§9). |
| 8 | The new account-security logic is complex, consensus-critical and an obvious target for AI-assisted bug hunting. | Valid | Formal specification (TLA+) plus property-based tests (§7.2). |
| 9 | Pruned signatures change the trust model of syncing nodes without saying so. | Valid | Weak subjectivity stated; at least 5 funded archive nodes (§6.4, §12). |
| 10 | Old ECDH memos will become readable, and users weren't told. | Valid | Explicit privacy notice; listed as a residual risk (§6.6, §12). |
| 11 | HSM support for SLH-DSA is rare. | Valid | Phase 0 check; isolated signer host as fallback (§8.1). |
| 12 | A 500-line plan can't go through as one BSIP. | Valid | BSIP breakdown PQ-0 … PQ-F (§9.1). |
| 13 | PQ memos lose the implicit sender authentication of static ECDH. | Rejected | The memo is part of the operation signed by the sender's authority; wallets must show the transaction's sender, not `memo.from`. Covered by the existing transaction signature. |

## Round 4 (revision 5)

Method change: instead of new attack brainstorming, round 4 checked the document
against the code's chain parameters and against itself (contradictions accumulated
over four patch rounds).

| # | Challenge | Verdict | Change |
|---|---|---|---|
| 1 | `maximum_transaction_size` = 2048 bytes and covers signatures (`db_block.cpp`), so every PQ transaction would be rejected. Missed by all previous rounds. | Valid, **showstopper** (confirmed in code) | Separate payload and signature size limits; message size limits raised (§6.10). |
| 2 | Q-day migration race: an attacker with a CRQC "migrates" all unmigrated ECDSA accounts to their own PQ keys. | Valid, critical | Delays apply to ECDSA accounts too from HF-PQ1; at sunset, pending changes authorised only by ECDSA are cancelled (§6.2). |
| 3 | An automatic ECDSA sunset (canary) with witnesses still on ECDSA would halt block production. | Valid, critical | Witnesses without a PQ signing key are not scheduled from HF-PQ1 + 6 months (§8.5). |
| 4 | A hash-based canary froze all transfers, although dual accounts are still protected by ML-DSA, so a needless chain halt. | Valid | Hash family disabled by canary proof; dual accounts continue on ML-DSA with outflow delay (§6.3, §6.14). |
| 5 | Contradictions: §6.2 still said "HF-PQ1" and "7 days" for features moved to HF-PQ1b / changed to 30 days; §6.3 relied on recovery and light limits before HF-PQ1b; §7.4 assumed the key registry at HF-PQ1. | Valid | All corrected; `emergency_outflow_limit` defined (§6.2, §6.3, §7.4). |
| 6 | System accounts (`committee-account`, `temp-account`, `null-account`, …) weren't handled by the dual-family rule and the delays. | Valid | Explicit rules (§6.11). |
| 7 | Unlimited pending changes could bloat the state. | Valid | Limits and fees per account (§6.11). |
| 8 | KPIs expected recovery-key adoption before HF-PQ1b delivers it. | Valid | Separate, later recovery targets (§8.5). |
| 9 | Sentinel griefing rules were left open. | Valid | Concrete proposal (§13 Q8). |

**Assessment after four rounds:** round 4 found a real showstopper (#1) and three
critical liveness / race issues, but only by checking against the code and for
consistency, not through new threat ideas. Further rounds by the same author have
clearly diminishing returns. The next useful review steps are:
1. split the plan into the BSIPs of §9.1;
2. independent review by BitShares core developers (protocol details such as #1);
3. independent review by cryptographers (canary construction, combiner, parameter
   choices);
4. a prototype of PQ-A on a private testnet. Size, limit and performance assumptions
   such as #1 are best found by running code.

## Round 5 (revision 6)

Method: a deeper check of how BitShares actually handles fees, signatures, time and
wallet storage, plus a **complexity audit** (is every mechanism worth its code?).

| # | Challenge | Verdict | Change |
|---|---|---|---|
| 1 | The signature fee had no payer: Graphene charges fees per operation, with no transaction-level fee. A fee by bytes also can't be known before signing, yet the fee is part of the signed data. | Valid (confirmed in code) | Fee added to the first operation's fee, computed from signature counts per scheme (fixed sizes) (§6.8). |
| 2 | Delays counted in `head_block_time` keep running during a chain halt, when nobody can cancel, so malicious changes mature at restart. | Valid | Delays require elapsed time **and** a minimum number of produced blocks (§6.9). |
| 3 | DEX-aware value accounting for vault and light-profile limits needed price feeds in the authority logic, with many edge cases (pools, collateral, off-market orders): a large consensus attack surface. | Valid (complexity) | Replaced by vault **accounts** where every operation is delayed; light profile without chain limits; emergency mode delays all value-moving operations (§6.2, §6.3, §4.1). |
| 4 | The special `canary_claim_operation` was unnecessary: an ordinary account owned by the canary key does the same, and its transaction signature already prevents front-running. | Valid (complexity) | Canaries are ordinary accounts; detection hooks into authority checks (§6.14). |
| 5 | The key registry saves ~13 % size but adds state, fees and code. | Valid (complexity) | Deferred until measured throughput requires it (§6.4). |
| 6 | Duplicate-signature detection and the "unnecessary signature" check depend on recovered keys (`transaction.cpp`). | Valid (confirmed in code) | Re-implemented on commitments (§6.11). |
| 7 | Wallet storage (`map<public_key_type,string>` of WIF keys) doesn't fit ~4 kB ML-DSA keys. | Valid (confirmed in code) | Wallet v2 stores encrypted seeds only (§6.13). |
| 8 | No performance gate: dual-implementation verification of SLH-DSA in a full block might not fit the 3 s interval. | Valid | Benchmark gate < 1 s per worst-case block using `precompute_parallel` (§7.4). |
| 9 | The P2P limit `MAX_MESSAGE_SIZE` is exactly 2 MiB, so any block-size step needs a coordinated networking release first. | Valid (confirmed in code) | Stated explicitly (§6.10, §7.4). |
| 10 | Remove dual signatures for active keys to cut complexity as well? | Rejected | They are the core protection against a silent single-family break; complexity cuts target secondary mechanisms only. |

**Net effect:** for the first time, a review round made the plan **simpler**: three
mechanisms were removed or deferred (DEX-aware limits, canary operation, key registry).
Two protocol gaps (fee payer, halt-safe delays) and three code-level assumptions were
fixed. The recommendation from round 4 stands: next comes the BSIP split, external review
and a PQ-A prototype.

## Round 6 (revision 7)

Method: verify the plan's **sources and facts**, and check whether the document is
still usable by its readers.

| # | Challenge | Verdict | Change |
|---|---|---|---|
| 1 | The sunset date (end of 2031) rested on a BSI claim taken from an **image caption** in a news article. | Valid | The date is now justified on its own reasoning; the BSI claim is marked as weak and must be checked against TR-02102-1 (§2.1, §2.3). |
| 2 | The lattice-attack figures (CIRG: > 2^1000 steps) and the NSA advice came from secondary reporting only. | Valid | Source-quality table; primary sources verified at gate G0 (§2.3, §9). |
| 3 | IR 8547 was summarised imprecisely ("ECDSA deprecated after 2030"). In the draft, only 112-bit algorithms are deprecated after 2030; 128-bit ECDSA such as secp256k1 is disallowed after 2035. | Valid | Corrected (§2.1). |
| 4 | Committee members still on ECDSA at an automatic sunset would leave the committee unable to pass emergency proposals: the same liveness problem as witnesses (round 4). | Valid | Committee liveness rule (§8.5). |
| 5 | Feed producers still on ECDSA at the sunset would freeze, their feeds expire, and margin calls / settlement stop for smartcoins and other MPAs. | Valid (BitShares-specific) | Readiness tracking per asset, owner outreach, backup producers (§8.6). |
| 6 | Dropping ECDH or adding HQC would need another memo format version. | Valid | The memo format lists its components (§4.2). |
| 7 | At ~940 lines, with five review logs (about 15 %) mixed into it, the plan was hard to read for the BSIP authors and reviewers it is meant for. | Valid | Review logs moved to this file; the plan keeps a summary (§14). |
| 8 | The linear dual-family check (`W_lattice < threshold ∧ W_hash < threshold`) might reject valid mixed authorities or accept bad ones. | Checked, sound | Worked examples confirm it is a sound sufficient condition. It can be conservative: some authorities that would actually need both families are rejected, which is the safe direction. No change. |

**Assessment:** round 6 found no new protocol vulnerability. The findings were about
evidence (weak sourcing for the sunset date), two more liveness dependencies of the same
kind as round 4, and readability. That confirms that internal review has reached its
limit. The plan is ready for the next steps: BSIP split, primary-source verification,
external review and a PQ-A prototype.

