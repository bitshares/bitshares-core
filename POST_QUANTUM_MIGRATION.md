# BitShares Post-Quantum Migration Plan

Status: **Draft / proposal, revision 6** (after five adversarial reviews; see §14–§18),
intended as the basis for one or more BSIPs.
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
| **IR 8547** | ECDSA/ECDH deprecated after 2030, disallowed after 2035 | Upper bound of the timeline |
| FIPS 180-4 / 202 / 197 | SHA-2 / SHA-3 / AES | Hashing, commitments, symmetric encryption |

The BSI also recommends ML-KEM and ML-DSA, and advises against classical public-key
cryptography beyond the end of 2031. **This plan uses end of 2031 as the ECDSA
sunset.**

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
| **Active authority** | **ML-DSA-65 AND SLH-DSA-SHA2-128s** (default) | ~10–12 kB per transaction (see §7.4) |
| Active authority, "light" profile (optional, from HF-PQ1b) | ML-DSA-65 only, **with a mandatory recovery commitment and a dual-family owner** | For trading / hot accounts. No chain-enforced spending limit (dropped in revision 6 as too complex); large balances belong in a vault account. Recovery remains possible if ML-DSA is disabled |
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

The result is safe as long as **any one** component holds. Encryption uses AES-256-GCM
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
   std::vector<char>  public_key;   // full key (empty only if a key registry is ever added, §6.4)
   fc::sha256         key_hash;     // SHA3-256 commitment when public_key is empty
   std::vector<char>  signature;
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
- **Trust model of pruning:** a node syncing from scratch without signatures has to trust
  the history anchor and the checkpoints instead of checking every signature itself. The
  plan requires at least 5 independent public archive nodes (operated by witnesses, paid
  via a worker proposal). Full verification from genesis stays possible for anyone.
- `pq_key_register_operation`: **deferred**, implemented only if measured throughput
  demands it. It would save about 2 kB per transaction (~13 %) at the cost of extra
  state, fees and code. Under the complexity budget (principle 10) that is not worth it
  up front.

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

- New chain parameters: `max_pq_signatures_per_trx`, `pq_signature_fee_per_kb`,
  `pq_key_register_fee`.
- All size checks are enforced during deserialization (DoS protection).
- **Verification-cost DoS:** SLH-DSA verification costs far more per byte than ECDSA.
  Nodes check the cheap parts first (sizes, fee payer balance, commitment match), then the
  ML-DSA half, then the SLH-DSA half. Peers that relay invalid PQ signatures are scored
  down and disconnected. The fee for signature bytes is charged per byte *and* per
  SLH-DSA signature.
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
  - ECDSA: hash-to-curve from a published seed.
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

- **Consensus nodes** use pinned, vendored implementations with formal guarantees where
  available, at fixed commits under `vendor/`:
  - PQ Code Package `mldsa-native` / `mlkem-native` (machine-checked proofs for core
    routines). Phase 0 has to confirm they are production-ready; the alternative is
    PQClean.
  - An SLH-DSA implementation chosen in Phase 0.
- **N-version verification:** every PQ signature in consensus code is verified by **two
  independent, vendored and pinned implementations**. The system OpenSSL is never used in
  consensus code. Otherwise a distribution update could make nodes disagree and split
  the chain.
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
- Segregated, prunable signatures (§6.4) keep ordinary nodes' storage close to today's
  size; only archive nodes carry the full load.
- The limit is raised in steps (2 → 4 → 8 MB), driven by measured demand, not up front.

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
- Missed targets trigger more outreach and fee incentives. The sunset date itself is not
  postponed.

## 9. Roadmap (aligned with NIST IR 8547 and BSI 2031)

| Phase | Target | Consensus | Content |
|---|---|---|---|
| **0 — Preparation** | Q1–Q2 2027 | — | Sign off this plan; write the BSIPs; **resourcing**: a funded worker proposal for at least 2–3 core developers plus an audit budget (two firms); benchmarks; check the hardware-wallet roadmap; confirm the vendored implementations; review rules, fuzzing and sanitizer CI; testnet. Decision gate G0: re-check the CIRG / NIST assessment of the lattice result. |
| **1 — fc crypto layer** | Q2–Q4 2027 | — | `fc::pq`: ML-DSA, SLH-DSA (ML-KEM afterwards), dual verification, KATs, fuzzing, first audit. **Go/no-go:** audit findings closed. |
| **2 — Non-consensus** | Q4 2027–Q1 2028 | — | Wallet: PQ keys, recovery key generation, offline signing; API support for commitments; P2P hybrid KEM (ECDH + ML-KEM) + dual node identity. |
| **3 — HF-PQ1 "exit ECDSA" (minimal)** | H2 2028 | **HF** | Only what the ECDSA exit needs: PQ commitments in authorities; v2 transactions and blocks with segregated signatures; dual-family signatures for owner, active and witnesses (allowed, not yet required); `disabled_pq_schemes` with its hard limits; simple delays (owner change 30 d, active / memo / signing-key / custom-authority / withdraw-permission changes 48 h, cancellable by the owner) as hard floors; history anchor; cryptanalysis canaries; fee caps; no new blinding; new fee parameters. ECDSA still valid. **Go/no-go:** two external audits, 3 months of public testnet, emergency drills passed. |
| **3b — HF-PQ1b "complete"** | ≤ 12 months after HF-PQ1 | **HF** | Account-security state machine (formally specified): recovery key (with confirmation against registrar backdoors), 48 h owner change with recovery co-sign, contest, dispute freeze, guardians, sentinels, vault accounts (delay everything), light profile. Memo v2 (ECDH + ML-KEM-1024, plus HQC-128 once standardised); HTLC v2; block size steps. Key registry only if throughput requires it. |
| **4 — Migration** | from HF-PQ1 to 2030 | — | Witnesses and committee first, then gateways, exchanges and large holders, then everyone. Public dashboard of the share of stake under dual-family authorities with a recovery key. Fee discount for upgrading. |
| **5 — HF-PQ2 "require"** | ≤ 2030 | **HF** | Dual-family (or light profile) authorities required for all new accounts, authority updates and witnesses; recovery commitment required; memo v2 only; withdrawal-only mode for blinded balances. |
| **6 — HF-PQ3 "sunset"** | **by end of 2031** | **HF** | ECDSA / ECDH no longer accepted. ECDSA-only accounts are frozen (see §10). History before the anchor is accepted only via the anchor. Pending proposals with ECDSA approvals expire. |
| **Emergency** | any time | **HF** | Pre-audited contingency hardforks (§6.3) activated via the fast path. |

### 9.1 BSIP breakdown

One BSIP per independently reviewable piece:

| BSIP | Content | Hardfork |
|---|---|---|
| PQ-0 (informational) | This plan, threat model, principles | — |
| PQ-A | PQ keys, commitments, `pq_signature`, v2 transactions and blocks, segregated signatures, dual-family rule | HF-PQ1 |
| PQ-B | Crypto-agility: `disabled_pq_schemes`, hard limits, fee caps, canaries | HF-PQ1 |
| PQ-C | Simple delays and history anchor | HF-PQ1 |
| PQ-D | Account security: recovery, contest, guardians, sentinels, vault, light profile | HF-PQ1b |
| PQ-E | Memo v2 / hybrid KEM, HTLC v2 (key registry only if needed) | HF-PQ1b |
| PQ-F | Require (HF-PQ2) and sunset (HF-PQ3) | HF-PQ2 / PQ3 |

## 10. Accounts that never migrate

- After HF-PQ3, ECDSA-only authorities are frozen. Nothing is confiscated.
- Unclaimed genesis balances / address authorities get a published claim deadline before
  HF-PQ3.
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
- **Stolen active key without vault mode** can spend liquid funds, as today. Vault mode
  and the light profile's limits are the mitigation; wallets should push users to use
  them for larger balances.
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

## 13. Open questions

1. Is the dual-signature default for active authorities worth roughly 3× fewer
   transactions per block, or should the light profile with limits be the default for
   small accounts? (Recommendation: dual by default; light as an opt-in from HF-PQ1b.)
2. Exact delay values (owner change 7 d, recovery 14 d, vault) and guardian rules.
   Users may lengthen the delays, never shorten them below the chain minimum.
3. Fast-path thresholds and review period for `disabled_pq_schemes`.
4. Swap ML-DSA for FN-DSA once FIPS 206 is final? Smaller, but the floating-point
   signing is harder to implement safely.
5. When to add HQC to the KEM combiner, and whether Classic McEliece (ISO, not NIST) should
   be offered as an option.
6. A long-term replacement for confidential transfers (hash-based proofs).
7. Canary bounty sizes and the delay N between a canary claim and the automatic disable.
8. Sentinel rules. Proposal: each sentinel may freeze at most twice per 30 days; the owner
   can remove a sentinel after 48 h; freezes by a sentinel expire after 7 days unless
   confirmed by the owner or the recovery key.
9. Fee-cap multiple for PQ signatures relative to ECDSA.
10. Number and funding of archive nodes.

## 14. Adversarial review (revision 2)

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

## 15. Adversarial review, round 2 (revision 3)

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

## 16. Adversarial review, round 3 (revision 4)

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

## 17. Adversarial review, round 4 (revision 5)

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

## 18. Adversarial review, round 5 (revision 6)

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
fixed. The recommendation from §17 stands: next comes the BSIP split, external review
and a PQ-A prototype.

