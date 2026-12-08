# BitShares Post-Quantum Migration Plan

Status: **Draft / proposal, revision 7** (after six adversarial reviews; summary in §14,
full log in `POST_QUANTUM_REVIEWS.md`), intended as the basis for one or more BSIPs.
Scope: `bitshares-core` (protocol, chain, net, wallet, app/API) and `bitshares-fc` (crypto layer).

---

## 1. Goal and security target

Move BitShares off quantum-vulnerable public-key cryptography (secp256k1 ECDSA, ECDH,
Pedersen commitments) to NIST-standardised post-quantum (PQ) cryptography. The design
must also hold up against **AI-accelerated cryptanalysis and AI-driven attacks**.

No system is unbreakable. The target here is **no single point of failure**: no single
broken algorithm, compromised key, implementation bug, malicious code contribution or
deceived user should be enough to steal funds or take over consensus.

Stated precisely (revision 2 over-promised here):
- **A broken algorithm** (one PQ family, one hash function) never allows theft or a
  consensus takeover.
- **A stolen secret** (one seed or device):
  - Changes to keys and authorities can be cancelled during a delay, and protected
    accounts end up frozen rather than stolen.
  - Liquid funds that an active key can spend are only protected if the account
    keeps them in a **vault account** (§6.2). Without one, a stolen active key can spend
    them, as today.
- **A captured governance majority** cannot disable the hash-based family or bypass
  account delays.

**Priority:** the threat that is certain is Shor's algorithm against the ECDSA keys,
which are all public today. Defending against a break of one PQ family matters, but it
must never delay getting off ECDSA. Wherever the two goals compete for time or
developers, the ECDSA exit wins (see the minimal first hardfork in §9).

| An attacker who... | ...is stopped by |
|---|---|
| builds a quantum computer (Shor) | No ECDSA / ECDH after the sunset; only PQ schemes accepted |
| breaks **one** PQ family (e.g. lattices, possibly found with AI help) | Dual-family signatures (lattice **and** hash-based) for every authority that controls value or consensus; `disabled_pq_schemes` |
| breaks one hash function | SLH-DSA and key commitments use different hash families (SHA-2 / SHA-3); recovery commitments hash with both |
| steals or phishes an owner key (AI social engineering, malware) | Time-delayed owner changes; a hidden, hash-protected recovery key can veto them |
| steals or phishes the recovery key | Recovery is delayed as well and can be contested by the owner; a contest freezes the account (optional guardians decide). No theft from one factor |
| finds a memory-safety or consensus bug, possibly with AI help | Formally verified PQ code, two independent verifier implementations, fuzzing, sanitizers, external audits |
| sneaks a subtle backdoor into the code (human- or AI-generated) | Mandatory human review rules, reproducible builds, signed releases, pinned dependencies |
| forges old history with broken legacy witness keys | A PQ-signed history anchor and hard-coded checkpoints |
| records encrypted memos today to decrypt them later | Hybrid encryption combining three KEM families; guidance to keep sensitive data off chain |

## 2. Baseline: NIST standards and recent research

### 2.1 NIST documents used

| Document | Content | Role in this plan |
|---|---|---|
| **FIPS 204 ML-DSA** | Module-lattice signatures | Lattice half of every dual signature |
| **FIPS 205 SLH-DSA** | Stateless hash-based signatures; security rests only on hash functions | Hash-based half of every dual signature; recovery keys |
| **FIPS 206 FN-DSA** (draft) | Compact lattice signatures (Falcon) | Optional replacement for ML-DSA once final |
| **FIPS 203 ML-KEM** | Module-lattice KEM | Memo / P2P key exchange (one of three components) |
| **HQC** (standard pending) | Code-based KEM | Second, non-lattice KEM component |
| **SP 800-227** | KEM usage, hybrid key establishment | KEM combiner |
| **SP 800-56C** | Key derivation | Combiner KDF |
| **SP 800-208** | Stateful hash-based signatures (LMS / XMSS) | **Excluded**: if one-time-key state is ever reused (e.g. a node restored from backup), the key is broken |
| **IR 8547** (initial public draft, Nov 2024) | Quantum-vulnerable public-key algorithms: those at 112-bit security deprecated after 2030; **all** of them, including 128-bit ECDSA/ECDH such as secp256k1, disallowed after 2035 | Upper bound of the timeline |
| FIPS 180-4 / 202 / 197 | SHA-2 / SHA-3 / AES | Hashing, commitments, symmetric encryption |

The BSI (German Federal Office for Information Security) also recommends ML-KEM and
ML-DSA, with a strong preference for hybrid use, and was reported to advise against
classical public-key cryptography beyond the end of 2031.

**This plan uses end of 2031 as the ECDSA sunset**, on its own reasoning:
- BitShares keys are *all* public, so the chain is maximally exposed on Q-day.
- The NIST 2035 cut-off is a last date for disallowing, not a safe date.
- Four years after HF-PQ1 is enough time to migrate.

The BSI figure supports the date but does not determine it. See §2.3 on source quality.

### 2.2 Lesson from the AI-found lattice result (Nov/Dec 2026)

Anthropic published four theoretical papers (found with unreleased Claude models)
describing a quantum algorithm against the structured lattices behind ML-KEM and ML-DSA.
At real parameter sizes the algorithm is far slower than known attacks. The CIRG
estimates more than 2^1000 quantum steps and sees no near-term threat. Anthropic and
CIRG recommend continuing the PQ transition with **hybrid, agile systems**.

What it tells us: AI makes cryptanalysis faster and cheaper. The next result could be
practical, and it could arrive with little warning. The design therefore assumes that
**any single mathematical assumption may fall**, and that the network must be able to
react within days, not years.

### 2.3 Source quality (verify in Phase 0)

Some inputs to this plan come from secondary reporting. Decisions must not rest on them
until the primary sources are checked:

| Claim | Source used so far | Quality | Phase 0 action |
|---|---|---|---|
| NIST standards and parameters (FIPS 203/204/205, SP 800-208/227) | NIST publications | Primary | — |
| IR 8547 dates | NIST initial public draft | Primary, but a draft | Check the final version |
| Lattice attack: quantum, > 2^1000 steps, no near-term threat | security-insider.de, clashreport.com, quoting CIRG / Anthropic | Secondary | Read the Anthropic papers and CIRG statement 1 |
| NSA advice of 2 Dec 2026 | clashreport.com | Secondary | Read the NSA statement |
| BSI: no classical public-key crypto after 2031 | Image caption on security-insider.de | **Weak** | Check BSI TR-02102-1 (current edition) |
| HQC sizes | Round-4 specification, approximate | Primary, pre-standard | Update once NIST publishes the standard |
| FN-DSA (FIPS 206) | Draft status | Primary, draft | Check status |

## 3. Design principles

1. **Diverse hardness assumptions.** Every authority that controls funds or consensus is
   protected by two independent families: module lattices (ML-DSA) **and** hash functions
   (SLH-DSA). An attacker has to break both.
2. **Hash-based root of trust.** The last line of defence (recovery keys) relies only on
   hash functions, the most conservative and most studied assumption. The key itself
   stays hidden behind a commitment until it is used.
3. **Higher security margins for long-lived keys.** Use NIST category 3 or 5 parameters
   where a key lives for years. AI-assisted cryptanalysis tends to chip away a few bits at
   a time, and the extra margin absorbs that.
4. **Crypto-agility with a tested emergency path.** Every key and signature names its
   scheme. Any scheme can be disabled by a pre-defined fast procedure, and accounts keep
   working on their remaining family.
5. **Time as a security layer.** Critical changes (owner keys, recovery) take effect only
   after a delay that legitimate users can veto. This defeats instant theft, whatever
   broke.
6. **Assume the implementation is attacked.** Use formally verified code, compare two
   independent implementations, fuzz continuously, and audit externally.
7. **Assume contributors can be deceived or impersonated.** Supply-chain controls and
   mandatory human review for all crypto and consensus code.
8. **Minimise long-lived secrets on chain.** Encrypted data on a public chain is exposed
   forever, so it should be avoided where possible and protected with several
   independent schemes where not.
9. **One factor → at worst a freeze (for authority changes and vault accounts).** No single
   key, scheme or governance action may change authorities or move vault-account funds unless a
   second, independent factor agrees or a vetoable delay has passed.
10. **Deliver in small steps, with a complexity budget.** Every consensus feature must
    justify its code against the risk it removes; complex consensus code is itself an
    attack surface. A minimal, auditable first hardfork beats a complete design
    that never ships. Features that do not block the ECDSA exit come later.
11. **Detect, don't just hope.** Publicly verifiable canaries (§6.14) prove that a scheme
    has been broken and disable it automatically, without waiting for governance.

## 4. Algorithm profile

### 4.1 Signatures

| Role | Required (from HF-PQ2) | Notes |
|---|---|---|
| **Owner authority** | **ML-DSA-87 AND SLH-DSA-SHA2-192s** (dual signature, threshold covers both) | Category 5 + 3; rarely used, so size doesn't matter |
| **Recovery key** (new, §6.2) | **SLH-DSA-SHAKE-256s**, stored only as a commitment `SHA-256(pk‖salt) ‖ SHA3-256(pk‖salt)` | Hash-only; uses a different hash family from the owner's SLH-DSA key; hidden until used |
| **Active authority** | **ML-DSA-65 AND SLH-DSA-SHA2-128s** (default) | ~13.2 kB per transfer, signatures and public keys included (measured, see §7.4) |
| Active authority, "light" profile (optional, from HF-PQ1b) | ML-DSA-65 only, **with a mandatory recovery commitment and a dual-family owner** | ~5.3 kB per transfer. For trading / hot accounts. No chain-enforced spending limit (dropped in revision 6 as too complex); large balances belong in a vault account. Recovery remains possible if ML-DSA is disabled |
| **Witness block signing** | **ML-DSA-65 AND SLH-DSA-SHA2-128f** | "f" variant for fast signing within the 3 s block interval |
| Committee member accounts | Same as owner profile | |
| P2P node identity | ML-DSA-65 AND SLH-DSA-SHA2-128f | Not consensus-critical |

Dual-family signatures protect against **cryptanalysis**, not against **device
compromise**. If both keys sit on the same device, malware gets both. That is what the
delays, vault accounts and recovery key are for. Owner keys should be on a different device
from active keys.

Authority weights already express "AND". For example, `key_auths = {mldsa: 1, slhdsa: 1}`
with `weight_threshold = 2` requires both signatures. From HF-PQ2 on, the chain enforces
that every satisfiable path through an owner, active or witness authority needs
signatures from **both families**. Account authorities that delegate to other accounts
are checked recursively.

Listing every satisfying subset of keys would take exponential time and could be used
for DoS. The check uses a linear sufficient condition instead, evaluated when an
authority is set or updated:

- Let `W_lattice` be the sum of weights of all lattice keys, plus the weights of
  delegated accounts whose own authority can be satisfied by lattice keys alone
  (computed recursively up to `GRAPHENE_MAX_SIG_CHECK_DEPTH`).
- `W_hash` is defined the same way for hash-based keys.
- The authority is valid only if `W_lattice < weight_threshold` **and**
  `W_hash < weight_threshold`.

The rule also covers **custom authorities** (BSIP 40) and **special authorities**.

**Hardware wallets:** SLH-DSA "s" signing is slow on microcontrollers (seconds or longer)
and PQ hardware wallets are still rare. Owner and recovery keys are used rarely, so this
is acceptable for them. For the active key, the hardware-wallet roadmap must be checked in
Phase 0. Until it is clear, active keys may live in software wallets (light profile for
hot accounts), while large balances stay in a vault account.

**Signing practice:** ML-DSA in **hedged** mode (the FIPS 204 default: fresh randomness
mixed with the key), so that a bad random number generator or a fault attack alone cannot
leak the key. Only the pure signing variants are used (no pre-hash), with empty context.
The existing domain-separated `sig_digest(chain_id)` is the message.

### 4.2 Key encapsulation (memos, P2P)

A **triple hybrid**: secp256k1-ECDH (until the sunset) + **ML-KEM-1024** + **HQC-128**
(once NIST finalises it). HQC-128 rather than HQC-256: its job is to cover a lattice
break, and ML-KEM-1024 already provides the high category. HQC-256 would add about 20 kB to
every memo. The combiner follows SP 800-227 / SP 800-56C:

```
K = HKDF-SHA-512( ss_ecdh ‖ ss_mlkem ‖ ss_hqc,
                  info = "BTS-KEM-v2" ‖ ct_ecdh ‖ ct_mlkem ‖ ct_hqc ‖ pk_recipient_commitment )
```

The result is safe as long as **any one** component holds. The memo format lists its
components explicitly (scheme ids), so ECDH can be dropped at the sunset and HQC added
later without introducing another memo version. Encryption uses AES-256-GCM
with a fresh 96-bit nonce derived from `K`.

### 4.3 Hashing

- New formats use only 256-bit hashes. v2 block and transaction ids move from `ripemd160`
  to SHA-256. HTLC v2 allows only SHA-256 and SHA3-256.
- Key commitments use **SHA3-256**, and SLH-DSA-SHA2 uses SHA-2. Breaking either hash
  family alone does not break both halves.

### 4.4 Sizes (bytes)

| Scheme | Public key | Signature / ciphertext |
|---|---|---|
| secp256k1 (today) | 33 | 65 |
| ML-DSA-65 / -87 | 1 952 / 2 592 | 3 309 / 4 627 |
| SLH-DSA-128s / 128f | 32 | 7 856 / 17 088 |
| SLH-DSA-192s / 256s | 48 / 64 | 16 224 / 29 792 |
| ML-KEM-1024 | 1 568 | 1 568 |
| HQC-128 (round-4 spec, approx.) | ~2 250 | ~4 430 |

## 5. Threat inventory: where vulnerable crypto lives today

1. **All account public keys are public** (`authority::key_auths`,
   `account_options::memo_key`). A quantum computer could take over every account.
   This is the top risk.
2. **Memos** (`protocol/memo.cpp`, ECDH + AES): anything recorded now can be decrypted
   later.
3. **Witness signing keys** (`witness_object::signing_key`, `signed_block_header`): forged
   blocks.
4. **Confidential transfers** (`fc::ecc::blind`, range proofs): commitments lose their
   binding property, so the blinded pool can be drained (losses are capped by
   `confidential_supply >= 0`).
5. **P2P** (`net/stcp_socket.cpp`, `hello_message`): peers can be impersonated and
   traffic decrypted.
6. **Legacy history**: once ECDSA is broken, old witness keys can sign an alternative
   history and serve it to nodes syncing from scratch (a long-range attack).
7. **160-bit hashes**: `ripemd160` block, transaction and checksum ids; HTLC `ripemd160` /
   `hash160`.
8. **Address authorities / unclaimed genesis balances**: hashed keys, safe until first use.
9. **Software and supply chain**: C++ node, vendored crypto, build and release pipeline.
   AI tools find and exploit bugs faster, for defenders and attackers alike.
10. **Users and operators**: AI-generated phishing, deepfake support calls, malicious
    wallet clones.

### Code inventory
- **fc**:
  - `include/fc/crypto/elliptic.hpp`, `src/crypto/elliptic_*.cpp` (ECDSA with key recovery,
    ECDH, BIP32, blinding / range proofs).
  - `vendor/secp256k1-zkp`.
- **core**:
  - `protocol/types.hpp` (`public_key_type`, `signature_type`).
  - `protocol/transaction.cpp` (`get_signature_keys()` relies on key recovery).
  - `protocol/block.hpp`, `protocol/authority.hpp`, `protocol/account.hpp`,
    `protocol/memo.cpp`, `protocol/confidential.hpp`, `protocol/htlc.hpp`,
    `protocol/witness.hpp`.
  - `chain/*_evaluator.cpp`, `net/stcp_socket.cpp`, `net/node.cpp`.
  - `wallet/*`, `plugins/witness`, `app/database_api*`.

## 6. Protocol design

### 6.1 Keys and signatures without key recovery

PQ schemes cannot recover a public key from a signature, so every signature names its key:

```cpp
struct pq_signature {
   uint8_t            scheme;       // enum, see fc::pq::scheme
   std::vector<char>  public_key;   // full key; hashed and matched against the commitment
   std::vector<char>  signature;
   extensions_type    extensions;   // key reference to the on-chain registry (§6.4)
};
```

**33-byte key commitments.** `public_key_type` stays 33 bytes:
`(0x10 + scheme) ‖ SHA3-256(pq_public_key)`. Compressed secp256k1 keys keep their `0x02` /
`0x03` prefix. The text form uses the prefix `BTSPQ…`.

This keeps authorities, account objects, key indexes and most APIs unchanged. Code that
turns `public_key_type` into an EC point must check the type first and fail cleanly.

### 6.2 Hash-based recovery and time-delayed owner changes

New account fields, added via extensions. The delays arrive with HF-PQ1; recovery,
contest, guardians, sentinels and vault arrive with HF-PQ1b:

- `recovery_commitment` (HF-PQ1b): 64 bytes, `SHA-256(pk‖salt) ‖ SHA3-256(pk‖salt)` of an
  **SLH-DSA-SHAKE-256s** key. The key is generated offline from its own seed and stored
  on paper or in a hardware wallet, never on a networked device.
- `owner_change_delay` (HF-PQ1): chain minimum 30 days (48 h with a recovery co-signature
  from HF-PQ1b), configurable upward by the user.

**The delays apply to every account from HF-PQ1 on, including accounts that are still
ECDSA-only.** This is deliberate (see "Q-day migration race" below).

Rules:
1. An owner-authority change becomes **pending**. It takes effect:
   - after 48 h if it is co-signed by the recovery key (and the recovery key is then
     considered used, see rule 5), or
   - after `owner_change_delay` (chain minimum **30 days**) if it is signed by the owner
     alone.

   During the delay, the current owner, the recovery key or a sentinel (rule 8) can
   cancel it. Revision 2 used 7 days with the owner alone, so a user offline for a week
   could lose the account to a single stolen factor.

   The delays (30 d, 48 h, 14 d) are **hard-coded floors in consensus**. Governance
   cannot lower them; users can only raise them. Otherwise a captured committee could
   shorten them and make theft easy.
2. **Active-authority, memo-key and witness signing-key changes, and anything else that
   grants spending power to another key or account**, are delayed by a chain minimum of
   48 h and can be cancelled by the owner (or, from HF-PQ1b, a sentinel). This covers
   `custom_authority_create/update` (BSIP 40), `withdraw_permission_create/update`, and
   changes to `owner/active_special_authority`. The rules
   apply in the same way when these operations run inside a **proposal**. The delay
   starts when the proposal executes, not when it was created. Today
   `account_update_operation` changes the active authority with only the active
   authority (`get_required_active_authorities` when `!is_owner_update()`), so a stolen
   active key could lock the user out immediately.
3. **Recovery:** a transaction reveals the recovery public key and salt, is signed with
   that key and names the new owner and active authorities. The account is frozen at once
   (no transfers, no authority changes). The new authorities take effect after
   `recovery_delay` (chain minimum 14 days).
4. **Contest:** during `recovery_delay`, the current owner authority (dual-family) can
   contest the recovery. A contested account enters a **dispute freeze**. Nobody can
   move funds until one side withdraws, or until the account's optional **guardians**
   (m-of-n other accounts, set in advance, with their own PQ authorities) decide. Without
   guardians the freeze stays until one side withdraws. Guardians can only decide a
   dispute. They cannot start a recovery, change authorities or move funds.
   Rationale: if exactly one of the two factors (owner, recovery key) is stolen, the
   attacker can at most freeze the account, never take the funds. A freeze can be
   resolved; theft cannot be undone.
5. After use, the recovery key is spent. A new `recovery_commitment` has to be set, and
   that change goes through `owner_change_delay`.
6. Optional **vault accounts** (HF-PQ1b): an account flagged as a vault has **every**
   operation that its active authority authorises (transfers, orders, HTLCs, proposals,
   custom authorities, withdraw permissions) delayed by `vault_delay` (user-set, minimum
   48 h). The owner, the recovery key or a sentinel can cancel them. Users keep trading
   funds in a normal (hot) account and savings in the vault.
   Revision 5 used value limits with DEX-aware outflow accounting instead. That needed
   price feeds inside the authority logic, had edge cases (off-market orders, liquidity
   pools, collateral) and was a large consensus attack surface. Delaying everything in a
   separate account gives the same protection with far simpler rules.
7. Wallets must never ask for the recovery seed during normal use. Recovery runs in a
   separate, offline-first flow. The migration guides treat "enter your recovery seed"
   prompts as phishing, by definition.
8. **Sentinels:** an account may name sentinel keys or accounts (e.g. a second device, a
   trusted person, or a third-party monitoring service). Sentinels can **only** cancel
   pending changes or trigger a freeze, never move funds or change authorities. They
   protect users who are offline when an attack starts. Their worst case is griefing
   (unwanted freezes), which the owner can remove after a delay.
9. **Registrar backdoor prevention:** `account_create_operation` is signed only by the
   registrar (`fee_payer() == registrar`), so whoever registers an account chooses all
   its keys. A malicious or compromised faucet could plant its own recovery commitment
   and later take the account. Therefore:
   - A recovery commitment set at creation stays **inactive** until the account
     confirms it with a transaction signed by its own (dual-family) owner authority.
   - Wallets generate all keys locally and check on chain that the commitments match.
   - Until the confirmation, the account shows as "unconfirmed" in wallets.

**Q-day migration race.** On the day a CRQC appears, an attacker's best move is to
"migrate" every account that hasn't migrated yet: derive its ECDSA private key and
replace its authorities with the attacker's own PQ keys. Countermeasures:
- Authority changes made by ECDSA-only authorities are subject to the delays above, so
  no instant takeover is possible.
- When the ECDSA sunset is activated (by schedule, by emergency hardfork or by the ECDSA
  canary), **all pending authority changes that were signed only by ECDSA authorities are
  cancelled**, and the affected accounts are frozen as described in §10.
- Accounts that migrate *before* the race (pending change already executed) are safe.
  The 30-day delay is the reason to migrate early, not at the last minute.

Why this helps against both AI and quantum: a stolen owner key, whether stolen by
quantum computation, a new mathematical attack or AI-assisted phishing, cannot take
over an account instantly. The recovery key cannot be attacked before it is used,
because only its double hash is public. Attacking it would mean breaking SHA-256 and
SHA3-256 preimage resistance at the same time.

### 6.3 Crypto-agility and the emergency path

- Chain parameter `disabled_pq_schemes` (a set of scheme ids). Signatures with a disabled
  scheme do not count towards any authority.
- **Fee caps:** the PQ signature fees are capped in consensus at a fixed multiple of the
  equivalent ECDSA transaction fee. A captured committee therefore cannot price users
  out of migrating, or push them back to ECDSA.
- **Hard limits, enforced by consensus and not changeable by parameter:**
  - At most one signature *family* (lattice or hash-based) may be disabled at a time.
  - The hash-based family can only be disabled by a hardfork **or by a canary proof**
    (§6.14), never by a governance vote. A canary claim is cryptographic evidence, not a
    decision, so the capture argument does not apply to it.
  - These limits stop a captured committee and witness set from switching off the only
    family an attacker cannot break.
- **Fast path:** a disable proposal gets a short review period (e.g. 24 h instead of the
  usual committee review period) **only if** it is approved by ≥ 2/3 of active witnesses
  **and** ≥ 2/3 of the committee. Enabling a scheme (again) always uses the normal,
  slower procedure. Disabling can never lock an account outright, because:
  - dual-family authorities keep the other family;
  - accounts that lose all usable keys can still use the recovery path (§6.2, from
    HF-PQ1b). Between HF-PQ1 and HF-PQ1b only dual-family accounts are protected this
    way; single-family PQ accounts are frozen until a hardfork resolves the situation;
  - while any scheme is disabled, authority checks fall back to requiring the remaining
    family **plus** a chain-wide 72 h delay for **all value-moving operations** of accounts
    that are left with a single usable family. No value limits or price-based
    accounting are involved (simplified in revision 6).
    This gives users time to react to whatever caused the emergency.
- Witnesses switch to producing blocks with their remaining family.
- Hardfork code for each contingency (lattice break, hash break, ECDSA break before the
  sunset) is merged, tested and audited **in advance**, behind hardfork times that are not
  yet set.

### 6.4 Wire format and on-chain key registry

- `signed_transaction_v2`: `vector<static_variant<compact_signature, pq_signature>>`.
  The P2P message types `trx_message_v2` / `block_message_v2` are added; v1 is kept for
  history.
- The v2 block header carries the witness dual signature and uses SHA-256-based block
  ids.
- **Segregated signatures:** in v2 the transaction id and the block merkle root cover the
  transaction *without* its signatures. Signatures get their own merkle root in the block
  header. Today, `processed_transaction::merkle_digest()` packs the whole signed
  transaction, so signatures can never be pruned. In v2, nodes may prune signatures of
  irreversible blocks older than a configurable age; archive nodes keep everything.
  Validated state never depends on pruned data.
  *Implemented differently for HF-PQ1:* BSIP PQ-A §5 keeps the v2 signatures in the block
  header. This is a much smaller change to block storage, P2P and APIs, but signatures
  cannot be pruned without changing block ids. A later hardfork can move them behind a
  merkle root if storage requires it (see the load test in §7.4).
- **Trust model of pruning:** a node syncing from scratch without signatures has to trust
  the history anchor and the checkpoints instead of checking every signature itself. The
  plan requires at least 5 independent public archive nodes (operated by witnesses, paid
  via a worker proposal). Full verification from genesis stays possible for anyone.
- **On-chain key registry (`pq_key_register_operation`, HF-PQ1b, BSIP PQ-E §6).** First
  deferred under the complexity budget (principle 10) until measurements demanded it. The
  load test (§7.4) now provides them, and the registry is planned. An ML-DSA public key
  (1,952 bytes for ML-DSA-65) is registered once. Signatures then refer to it by its
  33-byte commitment instead of carrying the full key:
  - Light transfer: 5,311 → ~3,390 bytes (−36 %); a 2 MiB block holds ~610 instead of 393.
  - Dual transfer: 13,206 → ~11,290 bytes (−15 %); the SLH-DSA signature dominates.
  - Only lattice keys are registered. SLH-DSA public keys are 32–64 bytes, so a reference
    would save nothing.
  - Entries are permanent. Historical transactions that refer to a key must validate again
    on replay. The registration fee (`pq_key_register_fee`) pays for the permanent state.
  - A reference may only point to a key registered in an earlier block. The key is then
    fixed state when the parallel pre-verification runs (§7.4).

### 6.5 History protection (long-range attacks)

- The HF-PQ1 block (moved from HF-PQ1b: it is cheap and must exist *before* any CRQC)
  commits to `SHA3-256` Merkle roots over all v1 block ids, and to a
  hash of the full chain state at the hardfork. This block is dual-signed with PQ keys.
- Releases ship hard-coded checkpoints (block number → v2 id), signed by the release
  keys (§7.3).
- After the sunset, nodes syncing from scratch accept v1 history only if it matches the
  anchor. A forged alternative history signed with broken ECDSA keys is rejected.

### 6.6 Memos and confidential data

- Memo v2 uses the triple-hybrid KEM (§4.2). Recipients publish `memo_pq_keys` (ML-KEM +
  HQC) in `account_options.extensions`.
- Wallets warn that on-chain encrypted data is permanent and recommend sending sensitive
  data off chain.
- **Privacy notice for existing memos:** every ECDH memo written so far will become
  readable once a CRQC exists. This cannot be fixed afterwards. Users have to be told
  plainly, so that anyone with sensitive old memos can take that into account (e.g.
  rotate credentials or secrets that were sent that way).
- Confidential (blinded) transfers: no new blinding from HF-PQ1 on; from HF-PQ2 on, existing
  blinded balances can only be withdrawn. Any future PQ replacement must use hash-based
  commitments and proofs (e.g. STARK-style) and goes through a separate BSIP.

### 6.7 Fees and limits

- New chain parameters (`pq_options`, PQ-A §9): `signature_fees` (a fee per signature, by
  scheme, §6.8), `max_pq_signatures_per_trx` and `maximum_transaction_signature_size`.
  `pq_key_register_fee` comes with the key registry (§6.4, PQ-E §6).
- All size checks are enforced during deserialization (DoS protection).
- **Verification-cost DoS:** SLH-DSA verification costs far more per byte than ECDSA.
  Nodes check the cheap parts first (sizes, fee payer balance, commitment match), then the
  ML-DSA half, then the SLH-DSA half. Peers that relay invalid PQ signatures are scored
  down and disconnected. Signature and key sizes are fixed per scheme, so the fee per
  signature and scheme also prices their bytes, and SLH-DSA can be priced higher for its
  verification cost.
- The block size limit has to grow (§7.4).

### 6.8 Who pays for signatures

Graphene charges fees **per operation** (each operation's `fee_payer()`). There is no
transaction-level fee, so the "signature fee" of §6.7 had no payer. Revision 6 defines
one:
- The signature fee is added to the required fee of the transaction's **first
  operation** and is paid by that operation's fee payer.
- It depends only on the **number of signatures per scheme**, not on bytes. ML-DSA and
  SLH-DSA signatures have fixed sizes, so the fee can be computed **before signing**:
  the fee is inside the signed data, so it must be known in advance.
- `get_required_fees` gets an optional argument listing the expected signature schemes,
  or derives them from `get_required_signatures`.

### 6.9 Delays measured in live chain time

If the chain halts (it has happened on Graphene chains), a delay measured only in
`head_block_time` keeps running while nobody can submit a cancellation. A pending
malicious change would then take effect the moment the chain restarts. Rule: a delay of
duration D has passed only when **both** at least D has elapsed **and** at least
`0.9 × D / block_interval` blocks have been produced since the change was submitted.
After a halt, the block count catches up only while users can transact again.

### 6.10 Transaction size limit (showstopper fixed in revision 5)

`chain_parameters::maximum_transaction_size` defaults to **2048 bytes**
(`GRAPHENE_DEFAULT_MAX_TRANSACTION_SIZE`). `db_block.cpp` checks
`trx.get_packed_size()`, which includes the signatures. A single dual-signed PQ
transaction (~13 kB) would be rejected. HF-PQ1 therefore:
- splits the limit into `maximum_transaction_payload_size` (operations etc., keeps
  today's 2048-byte default) and `maximum_transaction_signature_size` (default 64 kB,
  enough for multi-signature accounts with several dual signatures);
- raises the P2P `MAX_MESSAGE_SIZE` (`net/config.hpp`) to match;
- keeps `max_pq_signatures_per_trx` as an independent limit.

### 6.11 System and special accounts

The dual-family rule and the delays need explicit handling for system accounts:
- `committee-account`, `witness-account` and `relaxed-committee-account` are
  authorised through their members' accounts. The rule is applied recursively to the
  members, and the delay rules don't apply to the system account itself. Changes to
  these accounts already go through committee proposals with a review period.
- Duplicate-signature detection (`get_signature_keys()` throws "Duplicate Signature
  detected" based on *recovered* keys) and the "unnecessary signature" check are
  re-implemented for v2 on key commitments.
- `null-account`, `temp-account` and `proxy-to-self` have special authorities (no keys
  or a zero threshold). They are exempt from the dual-family rule and the delays, and
  stay unusable as today.
- **Pending-change limits:** at most 1 pending owner change and 4 other pending changes
  per account, each with a fee. This stops spam that would bloat the state.

### 6.12 Key derivation and password-derived keys

(This section was lost when the plan was rewritten for revision 1 and is restored here.)

- Wallet keys are derived deterministically from a master seed:
  `HKDF-SHA-512(seed, "BTS-PQ/" ‖ scheme ‖ "/" ‖ role ‖ "/" ‖ index)` → the FIPS 204 / 205
  key-generation seed.
- The master seed is ≥ 256 bits from the OS random number generator. Today's 16-word
  brain keys (`BRAIN_KEY_WORD_COUNT`) carry about 250 bits, which is enough even under
  Grover.
- The **recovery seed is generated independently** and is never derived from the master
  seed. Otherwise one leaked seed would reveal both factors.
- PQ schemes have **no public (non-hardened) derivation**. Watch-only wallets need the
  explicit public keys or commitments.
- **Password-derived keys are forbidden for PQ authorities.** The reference UI's
  "account + password" login derives keys from a password. The public keys (and later the
  commitments) are public, so attackers can guess offline. AI-assisted password guessing
  makes this much worse. Neither quantum resistance nor dual signatures help against
  weak secrets. The chain cannot detect how a key was made, so this is enforced in all
  reference wallets and in the migration guides. Any password-based mode must stretch the
  password with Argon2id using strong parameters, enforce a high-entropy minimum, and is
  allowed only for the light profile.

### 6.13 Wallet storage

`cli_wallet` stores keys as `map<public_key_type, string> keys` (WIF strings). ML-DSA
private keys are about 4 kB. Wallet format v2 therefore stores only the encrypted
**32-byte seeds** (master seed plus derivation paths) and derives keys when needed.
Export formats (`exported_account_keys`) are versioned in the same way. The recovery
seed is never stored in the wallet file.

### 6.14 Cryptanalysis canaries (automatic detection)

- For **each** accepted scheme (secp256k1 ECDSA, every ML-DSA and SLH-DSA parameter set),
  a **canary public key with no known private key** is fixed in the protocol and generated
  publicly ("nothing up my sleeve"):
  - ECDSA: hash-to-curve from a published seed (try-and-increment: the first
    `SHA-256("BTS-PQ-CANARY/secp256k1/" || seed || "/" || counter)` that is the
    x-coordinate of a curve point, with even y).
  - ML-DSA: public seed ρ and `t1` derived from a published seed.
  - SLH-DSA: `PK.seed` and `PK.root` derived from a published seed.
- Each canary holds a public bounty in BTS, funded from the reserve pool or a worker
  proposal.
- **Canaries are ordinary accounts** (e.g. `canary-mldsa65`), whose owner and active
  authority is the single canary key. The bounty is simply the account's balance.
  Anyone who can produce a valid signature can spend it with a normal transfer.
  The transaction signature already covers the recipient, so a relay cannot front-run
  the claim by copying the signature. Revision 4 specified a special
  `canary_claim_operation` with its own message format; that is dropped as unnecessary
  code.
- **Cryptographic review required:** for ML-DSA, a canary key built from random public
  components very likely has no matching short secret key at all. Phase 0 has to
  confirm with cryptographers that forging a signature for such a key is at least as
  hard as forging one for a real key (the security reductions suggest so). SLH-DSA and
  ECDSA canaries are standard constructions.
- A verification bug could fake a canary claim and trigger an unwanted disable. Because
  of N-version verification (§7.1), both independent implementations would need the
  same bug.
- **Consensus rule:** whenever a canary key satisfies an authority in an applied
  transaction, the chain **automatically adds that scheme to `disabled_pq_schemes`** (or,
  for ECDSA, activates the emergency sunset) after N blocks. No governance vote is
  needed. Canary accounts are exempt from the delays, so the claim takes effect at
  once.
- A valid canary signature can only come from breaking the scheme or from a verification
  bug. Both are emergencies anyway, so there are no false alarms that matter.
- The hard limits of §6.3 still apply: at most one family is disabled at a time. If a
  hash-based canary falls, SLH-DSA signatures stop counting. Dual-family accounts keep
  working on ML-DSA, plus the emergency outflow delay. Revision 4 froze all transfers
  instead, which would have halted the chain even though the lattice half still protects
  every dual account. If canaries of **both** families fall, all transfers are frozen
  and only a hardfork can proceed.
- Limitation: a careful attacker might never claim a canary and attack quietly instead.
  Canaries are an extra signal on top of dual-family authorities and monitoring, not a
  replacement for them.

## 7. Implementation assurance (defence against AI-found bugs)

### 7.1 Crypto implementations

- **Consensus nodes** use pinned implementations with formal guarantees where available:
  - Primary, vendored at fixed commits under fc's `vendor/`: PQ Code Package
    `mldsa-native` v2.1.0 / `mlkem-native` v2.1.0 (machine-checked proofs for core
    routines) and `slhdsa-c`. Phase 0 has to confirm they are production-ready; the
    alternative is PQClean.
  - Secondary: **OpenSSL >= 3.5** (an independent code base with its own ML-DSA, SLH-DSA
    and ML-KEM), pinned to one release (3.5.10, LTS until April 2030) and linked
    statically. fc builds it with `scripts/build-openssl-pq.sh`; consensus builds set
    `FC_PQ_REQUIRE_PINNED_OPENSSL=ON`.
- **N-version verification:** every PQ signature in consensus code is verified by **two
  independent, pinned implementations**. Whatever OpenSSL version the operating system
  ships is never used in consensus code. Otherwise a distribution update could make nodes
  disagree and split the chain.
  - A signature counts as valid only if **both** implementations accept it. Every node runs
    the same pinned pair, so the outcome stays deterministic.
  - On a disagreement, the signature is treated as invalid on every node, the node raises
    an alert and the input is reported. The block producer keeps producing.
  - Stopping block production was rejected: an attacker could halt the chain with one
    crafted input.
  - Upgrading either implementation requires a hardfork-style coordinated release.
- **Cross-architecture determinism:** optimised assembly / SIMD paths can differ between
  x86-64 and ARM64. A bug in one path would split the chain along hardware lines.
  Consensus verification uses each library's portable C path, unless CI proves that the
  optimised paths give identical results on random and adversarial inputs across all
  supported architectures.
- Required tests: the NIST ACVP / KAT vectors for every parameter set; cross-checks
  between the implementations; constant-time verification (e.g. with timing-leak test
  tools) for signing code paths.

### 7.2 Node software

- Continuous fuzzing of all deserialization (`fc::raw::unpack`), P2P messages, operation
  evaluators and API parsing, in the style of OSS-Fuzz.
- CI builds with AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer.
- **Formal specification of the account-security state machine** (delays, recovery,
  contest, guardians, sentinels, vault): a TLA+ (or similar) model, checked for
  properties such as "one factor never moves vault-account funds" and "every freeze can be
  resolved by the legitimate holder of two factors". Property-based tests derived
  from it. This logic is new, consensus-critical and exactly the kind of thing
  AI-assisted attackers will probe.
- Use AI-assisted code audits and red-teaming **defensively**, before each hardfork. The
  findings are fixed and re-reviewed by humans.
- External audits by at least two independent firms: fc PQ layer, consensus changes,
  wallet key handling.
- A bug bounty that explicitly covers the new code.

### 7.3 Supply chain and contribution integrity

- Changes to `libraries/fc/src/crypto`, `vendor/`, `libraries/protocol`, `libraries/chain`
  and `hardfork.d` need **two human reviewers**. At least one of them must be a designated
  crypto or consensus maintainer. This applies to AI-generated code too.
- No home-made cryptographic primitives. Vendor updates must be reviewed diff by diff.
- Reproducible builds; releases signed by several maintainers (threshold), with the
  signatures published. Release-signing keys move to SLH-DSA.
- SBOM per release; dependency pinning; protected branches; signed commits for
  maintainers.

### 7.4 Performance and capacity

| Transaction profile | Approx. size | Per 2 MB block |
|---|---|---|
| Dual, HF-PQ1 (ML-DSA-65 key inline + SLH-DSA-128s) | ~13.3 kB | ~150 |
| Light, HF-PQ1b (ML-DSA-65 key inline) | ~5.4 kB | ~370 |

Roughly 150 dual-signed transactions per 3 s block is about 50 TPS.

**Verification budget (Phase 0 benchmark gate):** a full block of worst-case
transactions must be verified, with both implementations (§7.1), in **under 1 s** on the
reference witness hardware. That leaves room within the 3 s interval for propagation
and application. Verification runs in parallel using the existing
`database::precompute_parallel` thread pool. The proposal is to
raise `maximum_block_size` to 8 MB (≈ 230 TPS dual) after load testing. That also requires
raising the P2P `MAX_MESSAGE_SIZE` (currently `1024*1024*2` in `net/config.hpp`, the
same as today's maximum block size) in a coordinated release before any step.

The costs have to be stated honestly:
- Full 8 MB blocks every 3 s are about 2.7 MB/s (≈ 22 Mbit/s sustained per peer
  connection) and up to ~85 TB of chain data per year.
- Real usage is far below full blocks, but the worst case defines the hardware
  requirements for witnesses and seed nodes.
- Segregated, prunable signatures (§6.4) would keep ordinary nodes' storage close to today's
  size, with only archive nodes carrying the full load. HF-PQ1 keeps the signatures in the
  block header (BSIP PQ-A §5), so every full node stores them. They make up over 99 % of a
  full post-quantum block (load test below).
- The limit is raised in steps (2 → 4 → 8 MB), driven by measured demand, not up front.

**Load test.** `performance_test -t pq_block_load_tests`
(`tests/performance/pq_block_load_test.cpp`) fills blocks with transfers in three profiles:
`ecdsa` (v1, today's baseline), `light` (v2, ML-DSA-65) and `dual` (v2, ML-DSA-65 +
SLH-DSA-SHA2-128s). It runs them at configurable maximum block sizes. It measures signing,
mempool admission and block production on the producer. On a second node without plugins, it
measures unpacking, the parallel pre-verification and `push_block` with full validation. It
also measures verification on one core, sizes and memory, and estimates propagation over
several hops (each node validates a block before it relays it). The settings are `PQ_LOAD_*`
environment variables, and the run can write a JSON report. The figures below are a first,
indicative run on a shared 4-vCPU cloud VM (Xeon @ 2.3 GHz, Release build, 3 s interval,
4 hops at 100 Mbit/s and 100 ms). They are not results on the reference witness hardware
(`tests/performance/pq_block_load_results/cloud-4vcpu-2026-12.json`; repeated runs vary by
about 10 %):

| Profile, block size | Trx/block (TPS) | Verification, one core | Receiving node, total | Propagation, 4 hops |
|---|---|---|---|---|
| dual, 2 MiB | 158 (53) | 0.17 s | 0.15 s | 1.7 s |
| dual, 4 MiB | 317 (106) | 0.34 s | 0.18 s | 2.5 s |
| dual, 8 MiB | 634 (211) | 0.64 s | 0.24 s | 4.0 s |
| light, 8 MiB | 1574 (525) | 0.49 s | 0.27 s | 4.2 s |
| ecdsa, 2 MiB | 17915 (5972) | 1.14 s | 0.55 s | 3.2 s |
| ecdsa, 8 MiB | 71688 (23896) | 4.75 s | 2.27 s | 11.8 s |

What this run shows, to be confirmed on the reference hardware:
- Post-quantum signatures are not the CPU limit. An 8 MiB block of dual transactions
  verifies within the 1 s budget on one core.
- Bandwidth is the limit for post-quantum blocks. At 100 Mbit/s per hop, transferring an
  8 MiB block takes ~0.7 s per hop, so the 4-hop estimate is longer than the 3 s interval.
  4 MiB blocks need ~1 Gbit/s links between witnesses, or fewer hops, to keep a margin.
- The CPU worst case is many small ECDSA transactions, not post-quantum ones. A full 2 MiB
  block of v1 transfers already exceeds the 1 s single-core budget today. At 8 MiB, mempool
  admission alone (~6,700 trx/s on one thread) cannot keep up with the 3 s interval. Raising
  the block size before HF-PQ3 raises this worst case too. The decision has to weigh it, for
  example with a separate limit on v1 bytes per block, or by raising the size only after the
  ECDSA sunset.
- Storage: full 8 MiB blocks every 3 s add ~88 TB per year, over 99 % of it signatures.
  Every full node keeps them, because the HF-PQ1 block format cannot prune them (§6.4). Real
  usage is far below full blocks. Still, if the limit goes to 8 MiB, a pruning hardfork
  should be planned with it.
- Signing a dual transaction costs ~0.5 s on one core (SLH-DSA-SHA2-128s). This is a wallet
  cost, not a node cost.

**Making transfers lighter.** Signatures and public keys are over 99 % of a post-quantum
transfer. Compression does not help, because they are close to random, and there is no
standardized aggregation of post-quantum signatures. Decided after the load test:

| Measure | Effect on a light transfer | Status |
|---|---|---|
| Batching: many operations under one signature set | ~50 bytes per transfer at 100 transfers | Works today; wallets and exchanges should use it (§8.2) |
| On-chain key registry (§6.4) | 5.3 → ~3.4 kB | Planned for HF-PQ1b (BSIP PQ-E §6) |
| Light profile as the default for active authorities | 13.2 → 5.3 kB compared with dual | Open decision (`BLOCKERS.md`) |
| FN-DSA-512 (FIPS 206) for the lattice half | ~0.7 kB together with the registry | Once FIPS 206 is final; added as a new scheme id |
| Pruning hardfork (signatures behind a merkle root) | Storage only, not bandwidth | Considered with the 8 MiB step |

Ruled out: ML-DSA-44 (below the chosen security level) and stateful hash-based signatures
(XMSS/LMS, SP 800-208, and Bitcoin's SHRINCS proposal, see below). A stateful key breaks if
a state is ever reused, for example from a wallet restored from a backup.

**Comparison with Bitcoin** (as of December 2026). Bitcoin has no post-quantum signatures on
mainnet, and no proposal is scheduled for activation. What exists:

| Bitcoin | Status | BitShares counterpart |
|---|---|---|
| BIP-360 "Pay-to-Merkle-Root" (P2MR): outputs commit to a merkle root of scripts, with no key-path spend. It adds no post-quantum signature scheme and protects only keys that were never revealed. Its witness is larger than a Taproot key-path spend (135 vs 66 bytes) | Draft BIP since February 2026; no Bitcoin Core pull request reported | 33-byte key commitments (§6.1), HF-PQ1 |
| SegWit (BIP-141): signatures are outside the txid, and the block weight counts witness bytes at a quarter. BIP-141 does not define pruning of witness data | Live since 2017 | v2 transactions: neither the id nor the signature digest covers signatures (PQ-A §4). Signatures have their own size limit and a fee per signature and scheme (§6.8) |
| SHRINCS and OP_CHECKSHRINCS: stateful hash-based signatures. A key's first signature is 324 bytes, and each further one adds 16 bytes. A wallet restored from a backup signs only with a stateless fallback of ~4.3–4.5 kB | Blockstream proposals (December 2025, May 2026). No BIP number, not a NIST standard, demonstrated on Liquid | Ruled out (below) |
| Pruned nodes delete old blocks after validating them | Live, local to each node | Pruning hardfork considered with the 8 MiB step (above) |

So Bitcoin hides keys, prices signature bytes separately, and leaves storage to pruned
nodes. Of these, BitShares already hides keys and has a separate signature limit. Bitcoin's
low throughput (a few transactions per second) means larger signatures mostly show up as
higher fees. With 3 s blocks and an order book, BitShares cannot absorb a drop in throughput
the same way.

SHRINCS has the smallest post-quantum signatures in this comparison, but it does not fit
BitShares:
- Its small sizes assume few signatures per key, which matches Bitcoin's practice of a new
  address for each payment. A BitShares account signs with the same active key again and
  again. By the published size formula, the stateful path reaches the size of the
  stateless fallback after about 250 signatures. From then on a signature is ~4.3 kB, more
  than a whole light transfer with the key registry (~3.4 kB), until the key is replaced
  (one transaction each time). The
  OP_CHECKSHRINCS post also quotes a compact path of ~580 bytes; how many signatures it
  lasts for has not been checked.
- The backup rule covers a restored wallet, not two live copies of one key, for example a
  standby witness node with the same key or a copied wallet file. Reusing a one-time key
  lets anyone forge signatures with it.
- It is not standardized, and there is no audited implementation that fc could vendor.
- Keys that sign rarely, such as owner keys, would keep small signatures, but size matters
  little for them.

FN-DSA-512 with the key registry reaches a similar size (~0.7 kB) without any signing state
and is on the NIST track (FIPS 206).

What BitShares takes from Bitcoin: fees steer what wallets do. SegWit priced signature bytes
separately from the start. BitShares charges per signature and scheme (§6.8). With the key
registry, a signature that references its key is ~1.9 kB smaller than one that carries the
key, but both pay the same fee. Whether references get a lower fee is an open decision
(`BLOCKERS.md`).

Sources: BIP-360 (version 0.12.1) and BIP-141 in the bitcoin/bips repository; Blockstream's
articles "SHRINCS: 324-byte stateful post-quantum signatures with static backups"
(2025-12-20) and "OP_CHECKSHRINCS: a hash-based signature opcode for post-quantum Bitcoin"
(2026-05-12). The SHRINCS draft BIP on the bitcoin-dev mailing list reportedly gives
different sizes (548 bytes stateful, ~5.8 kB stateless), probably because it counts
different overhead.

## 8. Operational security

### 8.1 Witnesses and committee
- Signing keys in HSMs or isolated signer processes. Phase 0 checks which HSMs support
  ML-DSA and SLH-DSA (support for SLH-DSA is still rare). The fallback is a hardened,
  isolated signer host with no network access except to the witness node. Both PQ keys of a witness are kept
  on separate machines (so one compromise doesn't give both halves).
- Sentry-node architecture; diverse hosting and jurisdictions.
- Practice key rotation and emergency switch-over regularly on the testnet.
- **Emergency upgrade commitment:** with AI tools, the time from a bug disclosure to a
  working exploit shrinks. Active witnesses commit to installing signed emergency releases
  within 24 h. Witnesses that fail to do so should be voted out.

### 8.2 Users, exchanges, gateways
- PQ-capable hardware wallets for owner and recovery keys; recovery key generated and
  stored offline.
- Exchanges, gateways and other high-volume senders **batch** payouts. One v2 transaction
  can carry many operations under one signature set. At 100 transfers per transaction, the
  ~13 kB of a dual signature set becomes ~130 bytes per transfer. The CLI wallet supports
  this through the transaction builder (`begin_builder_transaction`,
  `add_operation_to_builder_transaction`, `pq_sign_builder_transaction_v2`). Integration
  guides should show it.
- Wallets show the pending-change and recovery status prominently and send alerts when an
  owner change or recovery starts (as a defence against AI phishing).
- Official binaries and wallets are only distributed with signed releases (§7.3).
  Warnings about clones are part of the migration guides.

### 8.3 Monitoring and incident response
- A named crypto-watch rota follows NIST, CIRG, IACR ePrint and BSI.
- Severity levels with pre-defined actions:
  - **S1**: theoretical result, no practical impact. Review only.
  - **S2**: credible reduction in security margin. Raise parameters at the next hardfork.
  - **S3**: practical attack plausible within 2 years. Disable the scheme via the fast
    path; accelerate the sunset.
  - **S4**: practical attack now. Fast-path disable within 24 h, deploy the pre-audited
    emergency hardfork, freeze affected accounts and route them to recovery.
- Incident playbooks are rehearsed on the testnet at least once a year.

### 8.4 Ecosystem integration

Every client library, exchange, gateway and block explorer has to support v2 transactions
and PQ signatures. If integration is too hard, exchanges may delist BTS instead.
Countermeasures:
- Reference signing libraries with bindings for C/C++ (fc), JavaScript and Python. Use
  audited PQ libraries in each language and cross-test them against fc.
- Published test vectors for v2 serialization, commitments, dual signatures and the
  memo KEM.
- `cli_wallet` / a signing daemon as a drop-in signer for integrators that cannot
  implement PQ themselves.
- An integration programme (contacts, testnet faucet, deadlines) for exchanges and
  gateways, starting in Phase 2.
- Existing JSON APIs stay readable; new fields are additive.

### 8.5 Migration correctness and KPIs

- **"Migrated" means ECDSA alone can no longer satisfy the authority.** An authority with
  `{ecdsa: 1, pq: 1}` and threshold 1 is *not* migrated; it is still fully exposed to Shor.
- Wallet upgrades **replace** ECDSA keys (or raise the threshold so PQ is required).
  They don't just add PQ keys.
- KPIs, published monthly:
  - share of stake and of active accounts that are migrated;
  - share with a recovery commitment;
  - share of witnesses and committee members migrated;
  - number of integrations live.
- Targets:
  - 100 % of witnesses and committee members by 6 months after HF-PQ1 (enforced, see
    below);
  - ≥ 50 % of stake migrated (dual-family) by end of 2029, ≥ 90 % by end of 2030;
  - recovery commitments (available only from HF-PQ1b): ≥ 50 % of migrated stake by end of
    2030, ≥ 80 % by mid-2031. Revision 4 implicitly expected recovery adoption before
    the feature existed.
- **Witness liveness rule:** from HF-PQ1 + 6 months, consensus no longer schedules
  witnesses without a PQ signing key. Otherwise an automatic ECDSA sunset (canary) could
  leave too few block producers and halt the chain. If fewer than the minimum number of
  witnesses remain eligible, the PQ-ready witnesses with the most votes fill the
  schedule.
- **Committee liveness rule:** the same applies to committee members. From HF-PQ1 +
  6 months, approvals from committee members without a PQ authority no longer count
  towards `committee-account` proposals. Otherwise an automatic ECDSA sunset could leave
  the committee unable to pass the emergency proposals of §6.3. Liveness guard: while
  fewer than the minimum number of committee members are PQ-ready, every approval still
  counts.
- Missed targets trigger more outreach and fee incentives. The sunset date itself is not
  postponed.

### 8.6 Price feeds and market-issued assets

Smartcoins and other market-issued assets (MPAs) depend on price feeds from their feed
producer accounts (`feed_lifetime_sec`, `new_feed_producers`). If feed producers are
still ECDSA-only when the sunset (or an emergency sunset) arrives, their accounts freeze
and their feeds expire. Margin calls and forced settlements then stop working for those
assets.
- Feeds of committee-owned smartcoins come from witnesses or committee members, so the
  readiness rules of §8.5 cover them.
- For other MPAs, the dashboard (§8.5) tracks the share of feed producers that have
  migrated per asset. Asset owners are contacted from HF-PQ1 on and wallets show a
  warning for assets whose producers have not migrated.
- Asset owners should add migrated backup feed producers well before the sunset.

## 9. Roadmap (aligned with NIST IR 8547 and BSI 2031)

| Phase | Target | Consensus | Content |
|---|---|---|---|
| **0 — Preparation** | Q1–Q2 2027 | — | Sign off this plan; write the BSIPs; **resourcing**: a funded worker proposal for at least 2–3 core developers plus an audit budget (two firms); benchmarks; check the hardware-wallet roadmap; confirm the vendored implementations; review rules, fuzzing and sanitizer CI; testnet. Decision gate G0: re-check the CIRG / NIST assessment of the lattice result and verify all secondary sources (§2.3). |
| **1 — fc crypto layer** | Q2–Q4 2027 | — | `fc::pq`: ML-DSA, SLH-DSA (ML-KEM afterwards), dual verification, KATs, fuzzing, first audit. **Go/no-go:** audit findings closed. |
| **2 — Non-consensus** | Q4 2027–Q1 2028 | — | Wallet: PQ keys, recovery key generation, offline signing; API support for commitments; P2P hybrid KEM (ECDH + ML-KEM) + dual node identity. |
| **3 — HF-PQ1 "exit ECDSA" (minimal)** | H2 2028 | **HF** | Only what the ECDSA exit needs: PQ commitments in authorities; v2 transactions and blocks with segregated signatures; dual-family signatures for owner, active and witnesses (allowed, not yet required); `disabled_pq_schemes` with its hard limits; simple delays (owner change 30 d, active / memo / signing-key / custom-authority / withdraw-permission changes 48 h, cancellable by the owner) as hard floors; history anchor; cryptanalysis canaries; fee caps; no new blinding; new fee parameters. ECDSA still valid. **Go/no-go:** two external audits, 3 months of public testnet, emergency drills passed. |
| **3b — HF-PQ1b "complete"** | ≤ 12 months after HF-PQ1 | **HF** | Account-security state machine (formally specified): recovery key (with confirmation against registrar backdoors), 48 h owner change with recovery co-sign, contest, dispute freeze, guardians, sentinels, vault accounts (delay everything), light profile. Memo v2 (ECDH + ML-KEM-1024, plus HQC-128 once standardised); HTLC v2; block size steps; on-chain key registry (decided after the load test, §7.4). |
| **4 — Migration** | from HF-PQ1 to 2030 | — | Witnesses and committee first, then gateways, exchanges and large holders, then everyone. Public dashboard of the share of stake under dual-family authorities with a recovery key. Fee discount for upgrading. |
| **5 — HF-PQ2 "require"** | ≤ 2030 | **HF** | Dual-family (or light profile) authorities required for all new accounts, authority updates and witnesses; recovery commitment required; memo v2 only; withdrawal-only mode for blinded balances. |
| **6 — HF-PQ3 "sunset"** | **by end of 2031** | **HF** | ECDSA / ECDH no longer accepted. ECDSA-only accounts are frozen (see §10). History before the anchor is accepted only via the anchor. Pending proposals with ECDSA approvals expire. |
| **Emergency** | any time | **HF** | Pre-audited contingency hardforks (§6.3) activated via the fast path. |

**Implementation status (December 2026):** a first draft of the Phase 1 fc layer exists
in bitshares-fc (`fc::pq`; see its `POST_QUANTUM.md`):

- ML-DSA-65/87, the four SLH-DSA parameter sets and ML-KEM-1024, with dual verification
  against OpenSSL 3.5; commitments, canaries (including the ECDSA canary), key derivation,
  serialization, and a counter of verifier disagreements for alerting.
- The hybrid KEM of §4.2 (secp256k1-ECDH + ML-KEM-1024, HQC id reserved) with AES-256-GCM.
- Tests: NIST ACVP vectors, OpenSSL cross-checks, an independent recomputation of the KEM
  combiner.
- Assurance builds in CI: ASan/UBSan, differential libFuzzer targets (vendored code vs.
  OpenSSL), valgrind constant-time checks with a negative control, and fault injection of
  the dual verifier.

Since then, fc also has constant-time ECDH, Argon2id for the light profile, a
cross-architecture determinism digest, ARM64 CI, nightly long-running fuzzing, timing-leak
(dudect) tests and an audit package (`AUDIT.md`).

**Phase 0 / Phase 2 status (December 2026):**
- BSIP drafts PQ-0 and PQ-A … PQ-F are in `bsip-drafts/` (not yet submitted).
- bitshares-core uses the new fc. The cli wallet has non-consensus post-quantum commands
  (`pq_*`, `libraries/wallet/wallet_pq.cpp`): an encrypted master seed (§6.13), derived ML-DSA /
  SLH-DSA keys and commitments, dual-family key pairs per role (§4.1), recovery-key generation
  that is never stored (§6.2), digest signing and verification, the light profile with
  Argon2id (§6.12), and hybrid-KEM encryption of off-chain messages (§4.2). `crypto_api` has
  `pq_commitment` and `pq_verify`.
- P2P hybrid key exchange and dual node identity (`libraries/net`, option `p2p-pq-handshake`,
  default on), negotiated and backward compatible:
  - Each node offers a fresh ML-KEM-1024 key per connection in its hello (`user_data`
    field `pq_kem_ek`). Nodes without the feature ignore it.
  - A node that sees the peer's key sends `pq_handshake_message` (type 5018): an ML-KEM-1024
    ciphertext to that key, plus its post-quantum node identity (ML-DSA-65 and
    SLH-DSA-SHA2-128f, both required), which signs a transcript of the stcp ECDH secret, both
    hello keys and the ciphertext.
  - Right after that message the sender encrypts with
    `HKDF-SHA-512(ss_ecdh || ss_mlkem, "BTS-P2P-PQ/v1/session" || transcript)`, and the
    receiver switches at the same message boundary. Each direction uses the key the
    receiver offered, so one extra message per side suffices and nothing waits for a reply.
  - The identity seed is random and stored in `node_config.json`, independent of the
    secp256k1 node key (which a quantum attacker could recover from the public node id).
  - `network_get_connected_peers` shows `pq_session` (`hybrid`, `partial`, `legacy`) and the
    peer's `pq_identity` (both key commitments).
  - Tested with three real nodes (`app_test/three_node_network`): hybrid between two nodes
    with the feature, legacy with a node that has it switched off, transactions, blocks and
    sync across both.
  - Limits: an active attacker can strip the offer from the hello and force a legacy session
    (the stcp ECDH is unauthenticated, as before), so this protects against "record now,
    decrypt later", not against an active man in the middle; identity pinning per peer would
    be needed for that. The transport stays AES-256-CBC without a MAC, as before.
- Migration monitoring (§8.5, §8.6), non-consensus:
  - `get_pq_migration_stats` returns the KPI counts over a page of accounts (migrated, dual-family,
    light profile, recovery commitment, and the stake of each); dashboards add up the pages.
  - `get_pq_governance_readiness` counts the active witnesses with PQ keys and the committee
    members with a dual-family owner.
  - `get_pq_feed_producer_readiness` shows, per market-issued asset, which feed producers have
    migrated and whether the asset keeps its minimum number of feeds after an ECDSA sunset.
    The CLI wallet (`pq_get_feed_producer_readiness`) prints a warning if not.
- Published test vectors for integrators (§8.4) in `tests/pq_vectors/`: key commitments, v2
  transaction serialization and digest, a dual-family signed v2 transaction and memo v2 (hybrid
  KEM with fixed randomness, and a sealed memo). `chain_test/pq_vector_tests` checks them.
- Offline signing: `pq_sign_transaction_v2( tx, role, index, false )` returns a signed v2
  transaction that can be carried to an online node and sent with `broadcast_transaction_v2`.
- Timing on ARM64: the differences first seen on GitHub's ARM64 runners were analysed in fc
  (`POST_QUANTUM.md`): a measurement artifact for ML-KEM, and a by-design dependence on public
  values for SLH-DSA signing. No secret-dependent leak was found. An aarch64 review on
  dedicated hardware, with and without DIT, remains part of the external audit.

- Phase 3 start (HF-PQ1, BSIP PQ-A), behind the placeholder `HARDFORK_PQ1_TIME`
  (`libraries/chain/hardfork.d/PQ1.hf`, 2100-01-01 until a date is scheduled):
  - `libraries/protocol/pq.hpp`: key commitments in `public_key_type` (text form `BTSPQ…`,
    the legacy form of the same bytes is still accepted), `pq_signature` with the
    provided-key rule (both pinned verifiers, disabled schemes), the dual-family check
    (§6), the signature fee calculation (§7) and `pq_chain_options` (chain parameter
    extension `pq_options`: fees, `disabled_pq_schemes`, signature limits).
  - `libraries/protocol/transaction_v2.hpp`: `signed_transaction_v2` with segregated
    `any_signature` entries (ECDSA or `pq_signature`), the v2 digest
    `SHA-256(chain_id ‖ "BTS-TX/v2" ‖ trx)`, key collection (limits first, then ECDSA, ML-DSA,
    SLH-DSA) and the unchanged authority check on the provided keys.
  - v2 transactions in the chain: a v2 transaction keeps the v1 layout with empty
    `signatures`; its signature list travels in memory with the transaction
    (`signed_transaction::v2_signatures`) and is stored in the block header extension
    `v2_signatures` (covered by the witness signature and the block id; the empty extension
    serializes as before, so historical block ids do not change). Mempool, block production,
    pop and fork switching carry the signatures. `pq_options` limits and the signature fee
    (added to the first operation's required fee) are enforced. P2P message
    `trx_message_v2` (1002), API `broadcast_transaction_v2[_synchronous]`, CLI wallet
    `pq_set_dual_family_authority`, `pq_sign_transaction_v2`,
    `pq_sign_builder_transaction_v2` (online and offline signing) and
    `broadcast_transaction_v2`.
  - PQ-B hard limits 1 and 2: at most one family disabled; a committee proposal cannot add
    hash-based ids (checked at creation and execution).
  - PQ-B §6 fee cap: every fee per PQ signature is at most 10 × the transfer fee (checked
    in `chain_parameters::validate`, so fee schedule updates are covered too).
  - PQ-B §3 fast path: a committee proposal that only adds lattice ids to
    `disabled_pq_schemes` may use a 24 h review period; at expiration it executes only with
    the approvals of ≥ 2/3 of the active witnesses and ≥ 2/3 of the active committee
    members (their accounts), otherwise its expiration moves to the end of the normal
    review period.
  - PQ-B §5 canaries: seven canary accounts (keys from the published seed, still a
    placeholder) are created at the last maintenance before HF-PQ1. An applied operation
    that needs a canary account's authority emits `canary_triggered_operation` (virtual,
    op 78); after `N` = 100 blocks (placeholder) the scheme is disabled for good (committee
    parameter updates cannot re-enable it), or, for the secp256k1 canary, the emergency
    ECDSA sunset for transactions starts (v1 transactions and ECDSA entries are rejected).
    While both families are disabled, value-moving operations are frozen.
  - Witness PQ signing keys (PQ-A §5): `witness_update_pq_keys_operation` (op 81, delayed
    48 h), header extension `pq_witness_signatures` over a domain-separated header digest,
    validation (all keys of non-disabled schemes, nothing before HF-PQ1 or without keys),
    block production with PQ keys (witness option `pq-private-key`), CLI wallet
    `pq_set_witness_signing_keys` and `pq_get_witness_key_config`.
  - PQ-C §1–5 delayed authority changes: owner changes wait `max(30 d, owner_change_delay)`,
    active / memo key / witness signing key / custom authority / withdraw permission changes
    wait 48 h, both halt-safe (time and 90 % of the blocks). The fee is paid at submission;
    pending changes (`pending_authority_change_object`, 1.23.x) can be cancelled with the
    owner authority (`pending_change_cancel_operation`, op 79) and are applied in block
    processing (`pending_change_executed_operation`, virtual, op 80). Limits 1 owner + 4
    other per account; special and canary accounts are exempt. Database API
    `get_pending_authority_changes`, CLI wallet `pq_get_pending_changes`,
    `pq_cancel_pending_change`.
  - Memo v2 (PQ-E §1–3, gated by HF-PQ1 for now): account option extension `memo_pq_key`
    (hybrid ML-KEM-1024 + optional ECDH key, FIPS 203 check, change delayed 48 h) and
    `transfer_operation` extension `memo_v2` (`memo_data_v2`: sender and recipient key
    commitments plus the sealed message; AAD binds chain id and both commitments). Consensus
    checks that the memo is encrypted to the recipient's current key with exactly its
    components. Former `extensions_type` fields keep their serialization (`null_ext`). CLI
    wallet `pq_set_memo_key`, `pq_transfer`, `pq_issue_asset`, `pq_htlc_create`, `pq_read_memo`. `memo_v2` also exists on
    `override_transfer`, `asset_issue` and `htlc_create` (`withdraw_permission_claim` has no
    extension point).
  - PQ-C §7 liveness rules from `HARDFORK_PQ1_TIME + 180 days`: only witnesses with PQ signing
    keys are scheduled (vote-based schedule if fewer than `min_witness_count` qualify), and
    committee members need a dual-family owner for their approvals to count (all approvals
    count while fewer than `min_committee_member_count` members qualify).
  - PQ-B §4 while a scheme is disabled:
    - Dual-family accounts sign with the remaining family alone. Keys of disabled schemes
      are removed and the threshold is lowered by their weight (`pq_authority_view`).
    - Their value-moving operations are delayed 72 h and the owner can cancel them.
    - Single-family accounts that need a disabled scheme are frozen until they recover.
  - §8: `transfer_to_blind` and `blind_transfer` are rejected after HF-PQ1 (also inside new
    proposals); `transfer_from_blind` stays allowed.
  - Tests: `chain_test` suites `pq_protocol_tests`, `pq_transaction_v2_tests`,
    `pq_chain_v2_tests`, `pq_governance_tests`, `pq_delay_tests`, `pq_witness_tests`,
    `pq_memo_tests`, `pq_family_loss_tests`, `pq_history_anchor_tests` and
    `confidential_tests/confidential_disabled_after_pq1`;
    `cli_test/cli_pq_v2_transactions`; `app_test/trx_message_v2_round_trip`.
  - PQ-C §6 history anchor: the first PQ-signed block at least 10 minutes after HF-PQ1 carries
    `v1_history_root` and `state_hash` (the delay follows from the state hash measurements:
    about 5 s for mainnet's 1.0 GB state).
    That is a SHA3-256 Merkle root over all earlier block ids. Nodes keep it incrementally
    and validate it on application and replay. The anchor also carries `state_hash`, a
    SHA3-256 hash of the canonical state at the end of the last block before HF-PQ1
    (companion specification `bsip-drafts/bsip-pq-c-state-hash.md`).
  - HTLC v2 (PQ-E §4): SHA3-256 preimage hashes from HF-PQ1 on; after HF-PQ2 only SHA-256 and
    SHA3-256.
  - Parallel pre-computation: `database::precompute_parallel` verifies the v2 signatures from
    the block header in the transaction workers. That covers blocks from the network and
    replay. It caches the provided keys on the transactions
    (`precomputable_transaction::precompute_v2_signature_keys`), so block application does
    not check them serially.
  - Signed release checkpoints (PQ-C §6): checkpoint sets signed by at least two release keys
    of both families, compiled into releases or given as node options, enforced in
    `apply_block`; `programs/pq_release_tool` for the release process. Tests:
    `chain_test/pq_checkpoint_tests`.

**HF-PQ2 / HF-PQ3 (PQ-F) behind placeholder times** (`HARDFORK_PQ2_TIME`,
`HARDFORK_PQ3_TIME`; details in `bsip-drafts/bsip-pq-f.md`): dual-family owner and active
authorities for new accounts and authority updates, scheduling only of witnesses with
dual-family PQ keys (with a liveness guard), no v1 memos and SHA-256-only HTLCs from HF-PQ2;
from HF-PQ3 no v1 transactions or ECDSA signatures, cancellation of ECDSA-only pending
changes, expiry of ECDSA-approved proposals, no ECDH memo components. After the ECDSA
sunset (HF-PQ3 or the secp256k1 canary) blocks also need post-quantum witness signatures,
and only witnesses with post-quantum keys are scheduled. Tests:
`chain_test/pq_sunset_tests`.

**PQ-D, first part** (gated by HF-PQ1): recovery commitments (set at creation and confirmed
by the account's dual-family owner with `recovery_commitment_confirm_operation`, op 82, or
set through an owner change), and the light profile from HF-PQ2 (ML-DSA-65-only active
authority with a confirmed commitment and a dual-family owner); new accounts need a
commitment from HF-PQ2. CLI wallet `pq_set_recovery_commitment`,
`pq_confirm_recovery_commitment`. Tests: `chain_test/pq_recovery_tests`.

**PQ-D, second part** (gated by HF-PQ1): recovery with the SLH-DSA-SHAKE-256s recovery key
(op 83; the account is frozen at once, new authorities after at least 14 days, halt-safe),
contest by the dual-family owner with a dispute freeze until one side withdraws (ops 84,
85), guardians that decide a dispute m of n (op 87), and spent recovery keys (every exit
clears the commitment). CLI wallet
`pq_recover_account`, `pq_withdraw_recovery`, `pq_contest_recovery`, `pq_set_guardians`,
`pq_resolve_dispute`. Tests:
`chain_test/pq_recovery_tests`, `cli_test/cli_pq_recovery`.

**PQ-D, third part** (gated by HF-PQ1): owner changes co-signed by the recovery key take
effect after 48 hours and the recovery key can cancel pending changes (op 88); sentinels
cancel pending changes and freeze accounts for 7 days, at most twice per 30 days, with
owner confirmation (ops 89–91); vault accounts delay every operation of their active
authority (`vault_delay`, at least 48 hours). CLI wallet `pq_recovery_key_pending_change`,
`pq_set_sentinels`, `pq_sentinel_cancel`, `pq_sentinel_freeze`,
`pq_confirm_sentinel_freeze`, `pq_set_vault`. Tests: `chain_test/pq_account_security_tests`.
The state machine is model-checked in CI (`formal/pq_account_security/`): an explicit-state
checker in Python and the same model in TLA+, checked with TLC.

Everything in BSIPs PQ-A to PQ-F that can be implemented now is implemented, behind the
placeholder hardfork times, and tested; the PQ-D model traces are replayed on the chain.
What remains is outside the code: human review (two reviewers for consensus code), the
two external audits, timing measurements on dedicated hardware, OSS-Fuzz's acceptance of
the project (files in `bitshares-fc/oss-fuzz/`), the final hardfork times and the canary
seed (release decisions), HQC (NIST has published no FIPS 207 draft yet) and FN-DSA (FIPS 206
not final).

### 9.1 BSIP breakdown

One BSIP per independently reviewable piece:

| BSIP | Content | Hardfork |
|---|---|---|
| PQ-0 (informational) | This plan, threat model, principles | — |
| PQ-A | PQ keys, commitments, `pq_signature`, v2 transactions and blocks, segregated signatures, dual-family rule | HF-PQ1 |
| PQ-B | Crypto-agility: `disabled_pq_schemes`, hard limits, fee caps, canaries | HF-PQ1 |
| PQ-C | Simple delays and history anchor | HF-PQ1 |
| PQ-D | Account security: recovery, contest, guardians, sentinels, vault, light profile | HF-PQ1b |
| PQ-E | Memo v2 / hybrid KEM, HTLC v2, on-chain key registry | HF-PQ1b |
| PQ-F | Require (HF-PQ2) and sunset (HF-PQ3) | HF-PQ2 / PQ3 |

### 9.2 Effort and schedule estimate (basis for the Phase 0 worker proposal)

These are estimates from the plan's scope, not measurements. They assume experienced
Graphene / C++ developers, include testing (about 30 %), and are uncertain by about
±50 %.

| Work package | Effort (person-months) |
|---|---|
| Phase 0: BSIPs, benchmarks, source verification, library selection | ~6 |
| fc crypto layer: ML-DSA, SLH-DSA, ML-KEM, two implementations each, KATs, fuzzing, cross-architecture CI | 6–9 |
| **HF-PQ1** (PQ-A/B/C): commitments, `pq_signature`, v2 formats, signature checking without key recovery, dual-family rule, size limits, agility, canaries, delays, history anchor, fees, witness signing, liveness rules, APIs, basic wallet | **18–30** |
| HF-PQ1b (PQ-D/E): account-security state machine with formal model, vault accounts, memo v2 / hybrid KEM, HTLC v2 | 15–24 |
| Ecosystem: JS / Python libraries, test vectors, signing daemon, reference UI, exchange support | 12–18 |
| HF-PQ2 / HF-PQ3 | 4–8 |
| **Total** | **~60–95 (5–8 person-years)** |

External audits come on top: two firms per hardfork, each about 2–3 months of calendar
time.

**Calendar time with 3 developers, starting Q1 2027:**

| Milestone | Duration | Expected |
|---|---|---|
| Phase 0 | 3–4 months | mid-2027 |
| fc + HF-PQ1 development | 12–15 months | |
| Audits + 3 months of public testnet | 4–6 months | |
| **HF-PQ1 live** | ~20–27 months after start | **Q3 2028 – Q1 2029** |
| **HF-PQ1b live** | +12–15 months | **late 2029 – early 2030** |
| HF-PQ2 / HF-PQ3 | fixed by the calendar | 2030 / end of 2031 |

The roadmap's H2 2028 target for HF-PQ1 is at the **optimistic end** of this range, so
there is little slack before the 2031 sunset.

Sensitivities:
- **One developer instead of three** roughly doubles the engineering time. HF-PQ1 would
  slip towards 2030 and the 2031 sunset would be at risk (gate G1, §12).
- **AI-assisted coding** can shorten implementation and testing. It does not shorten the
  real bottlenecks: the mandatory human reviews (§7.3), the audits and the testnet period.
- **Emergency path:** if a CRQC appears early, only HF-PQ1 and the emergency sunset are
  essential. That is about 2 years from a funded start.

## 10. Accounts that never migrate

- After HF-PQ3, ECDSA-only authorities are frozen. Nothing is confiscated.
- Unclaimed genesis balances / address authorities can no longer be claimed after HF-PQ3
  (or the emergency sunset): a claim needs an ECDSA signature. There is no separate
  deadline; claiming in time is the holder's responsibility. Nothing is confiscated.
- Research item: a PQ-safe late recovery for keys derived from brain keys. The owner
  proves knowledge of the brain-key preimage with a hash-based zero-knowledge proof
  (STARK) and installs a dual-family authority, subject to a long delay (e.g. 90 days).

## 11. Testing

- Unit tests at every hardfork boundary (before / at / after `HARDFORK_PQ*_TIME`).
- Full mainnet replay with the new binaries.
- Long-running public testnet with mixed ECDSA / light / dual accounts. Emergency drills:
  disable ML-DSA, disable SLH-DSA-SHA2, mass recovery.
- Load tests at 8 MB blocks with dual-signed transactions.
- Interop tests against at least one independent client library (JS or Python).

## 12. Residual risks (stated honestly)

- **Simultaneous break of lattices and the hash functions in use.** There is no remaining
  defence beyond the recovery key, which uses different hash functions. This is considered
  very unlikely: SHA-2 and SHA-3 have decades of analysis and Grover gives only a
  quadratic speed-up.
- **Compromise of a majority of witnesses or the committee** (any cause). This is a
  governance risk and is out of scope for cryptography. It is mitigated by delays and by
  public monitoring.
- **Users who lose their recovery key and whose owner key is compromised** can lose
  funds. Education and wallet UX are critical.
- **Throughput:** dual signatures cost capacity. The light profile limits that cost
  without exposing large balances.
- **Dispute-freeze griefing:** a thief holding one factor can freeze an account
  indefinitely if no guardians are set. That is a deliberate trade (a freeze instead of
  theft); wallets should encourage setting up guardians.
- **Stolen active key** can spend the funds of a normal (non-vault) account, as today.
  Vault accounts are the mitigation; wallets should push users to keep larger balances
  in one.
- **Same-device compromise** defeats dual-family signatures, which only protect against
  cryptanalysis.
- **Silent cryptanalysis:** an attacker who never claims a canary is detected only by
  monitoring and its effects. Dual-family authorities are the protection here.
- **Old memos:** ECDH memos already on chain will become readable to whoever runs a
  CRQC. This cannot be fixed afterwards (§6.6).
- **Pruned nodes trust anchors:** nodes that sync without signatures rely on the history
  anchor and checkpoints (weak subjectivity); archive nodes remain the ground truth.
- **Users between HF-PQ1 and HF-PQ1b:** without a recovery key, honest owner-key rotation
  takes 30 days.
- **Delivery risk:** BitShares has limited core-developer capacity. If HF-PQ1 is not funded
  by mid-2027, the 2031 sunset is at risk. This is the largest *practical* risk to the
  whole plan and is tracked as gate G1.

## 13. Decisions on the former open questions

The questions of earlier revisions are decided as follows. Each decision is what the
reference implementation does; the committee parameters can still be changed by the committee
within their consensus limits, the constants only by a hardfork.

1. **Dual signatures by default.** Owner and active authorities are dual-family by default
   (from HF-PQ2 required for new accounts and authority updates). The light profile
   (ML-DSA-only active) is an opt-in that needs a confirmed recovery commitment and a
   dual-family owner (PQ-D section 9). Reason: the cost is about 3× fewer transactions per
   block at the signature-size limit, which BitShares' current load does not reach, while a
   single-family default would leave most accounts without protection against a break of
   their one family.
2. **Delays and guardian rules.** Owner change 30 days (floor; users may set up to 365 days),
   spending-power changes 48 h, owner change co-signed by the recovery key 48 h, recovery
   14 days (floor), vault operations at least 48 h, sentinel removal 48 h. Guardians: m of n
   with n ≤ 10, each guardian with a dual-family owner; they only decide disputes. Users may
   lengthen every delay, never shorten it below the floor.
3. **Fast path for `disabled_pq_schemes`.** Review period 24 h, if at execution ≥ 2/3 of the
   active witnesses and ≥ 2/3 of the active committee members approve; only adding lattice ids.
4. **FN-DSA.** ML-DSA is not replaced. FN-DSA may be added as a further lattice scheme with a
   new scheme id once FIPS 206 is final and an implementation with constant-time, integer-only
   signing is available; until then nothing is implemented. Reason: FN-DSA's smaller
   signatures do not outweigh the risk of its floating-point signing for keys that wallets
   use daily.
5. **HQC and Classic McEliece.** HQC-128 joins the hybrid KEM as component 3 (already
   reserved, and the combiner already defines its place in the key derivation) once NIST
   publishes FIPS 207; as an additive change it needs new key and ciphertext formats but no
   new combiner. Classic McEliece is not offered: it is not a NIST standard and its public
   keys (≥ 261 KB) do not fit memo keys or P2P handshakes.
6. **Confidential transfers.** Blinded balances are withdrawal-only from HF-PQ1 (PQ-A section
   8). A post-quantum replacement (hash-based proofs) is not part of this migration; it needs
   its own BSIP once a proof system with acceptable proof sizes is standardised or reviewed.
7. **Canaries.** The delay between a canary claim and its effect is N = 100 blocks. The seed
   `S` is the hash of a Bitcoin block whose height the HF-PQ1 release candidate announces at
   least 100 Bitcoin blocks in advance; the release replaces the placeholder
   `pq_canary_seed` with it. Bounty sizes are not part of the protocol: the canary accounts
   are funded by a worker proposal or from the reserve pool, and anyone can add funds.
8. **Sentinel rules.** As proposed: each sentinel may freeze at most twice per 30 days, a
   freeze expires after 7 days unless the owner or the recovery key confirms it, the owner can
   remove a sentinel after 48 h, and at most 10 sentinels per account.
9. **Fee cap.** A PQ signature fee may not exceed 10 × the transfer fee (consensus check on
   every fee schedule update).
10. **Archive nodes.** The protocol does not depend on them: nodes start from the history
    anchor and the signed release checkpoints. For full-history verification, at least three
    independently operated archive nodes should be funded by a worker proposal; operating
    them is up to the community.

Further decisions made during implementation: no separate `pending_change_fee` (the delayed
operation's own fee is charged at submission, and the limits of PQ-C section 3 bound the
number of pending changes); at most 16 PQ signatures per transaction (committee parameter);
release checkpoints need at least two release keys of both signature families.

What remains outside this plan's control: the final hardfork times, the canary seed value
(fixed at release, see 7), FIPS 206 and FIPS 207, human review, and the external audits.

## 14. Review history

The plan went through six adversarial review rounds. The full findings, verdicts and
changes are in **`POST_QUANTUM_REVIEWS.md`**. Key outcomes:

| Round | Revision | Most important outcome |
|---|---|---|
| 1 | 2 | Contestable recovery; pinned dual verification without halting; minimal first hardfork |
| 2 | 3 | Precise security goal; delayed active-key changes; canaries; password-derived keys forbidden |
| 3 | 4 | Registrar backdoor closed; custom authorities / proposals covered; governance-capture floors |
| 4 | 5 | **2048-byte transaction limit** (showstopper); Q-day migration race; witness liveness |
| 5 | 6 | Fee payer and halt-safe delays; three mechanisms simplified or deferred |
| 6 | 7 | Source quality checked; committee and price-feed liveness; review logs moved out of the plan |
