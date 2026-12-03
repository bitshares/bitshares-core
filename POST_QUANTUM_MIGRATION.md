# BitShares Post-Quantum Migration Plan

Status: **Draft / proposal** — intended as the basis for one or more BSIPs.
Scope: `bitshares-core` (protocol, chain, net, wallet, app/API) and `bitshares-fc` (crypto layer).

---

## 1. Goal

Move BitShares off quantum-vulnerable public-key cryptography (secp256k1 ECDSA, ECDH,
Pedersen commitments over secp256k1) to the algorithms standardized by **NIST**, and do
it before a cryptographically relevant quantum computer (CRQC) exists — following NIST's
own transition timeline.

## 2. What NIST recommends (the baseline for this plan)

| NIST document | Content | Relevance for BitShares |
|---|---|---|
| **FIPS 204 — ML-DSA** (Aug 2024) | Module-lattice signatures (ex CRYSTALS-Dilithium). Parameter sets ML-DSA-44 / -65 / -87 (security categories 2 / 3 / 5). | **Primary replacement for ECDSA** (transactions, block signing, node identity). |
| **FIPS 205 — SLH-DSA** (Aug 2024) | Stateless hash-based signatures (ex SPHINCS+). Security rests only on hash functions. | **Conservative option for cold / owner keys** where signatures are rare and size matters less. |
| **FIPS 206 — FN-DSA** (draft) | Lattice signatures (ex Falcon); much smaller signatures. | **Later size optimisation** once finalised; tricky constant-time floating point when signing. |
| **FIPS 203 — ML-KEM** (Aug 2024) | Module-lattice KEM (ex CRYSTALS-Kyber). ML-KEM-512 / -768 / -1024. | **Replacement for ECDH**: encrypted memos, P2P handshake. |
| **HQC** (picked March 2025, standard pending) | Code-based backup KEM. | Keep the KEM layer algorithm-agile so HQC can be added. |
| **SP 800-227** | Guidance on using KEMs, including hybrid (classical + PQ) key establishment. | Hybrid ECDH + ML-KEM during the transition. |
| **SP 800-208** | Stateful hash-based signatures (LMS / XMSS). | **Not recommended** for BitShares: one-time-key state can be reused by mistake (e.g. a witness node restored from backup). |
| **NIST IR 8547** (transition) | Quantum-vulnerable algorithms (ECDSA, ECDH, RSA) **deprecated after 2030, disallowed after 2035**. | **Sets the timeline:** PQ must be usable well before 2030, and ECDSA must be switched off by 2035 at the latest. |
| FIPS 180-4 / FIPS 202 (SHA-2 / SHA-3), FIPS 197 (AES) | Symmetric primitives. | SHA-256, SHA-512 and AES-256 stay safe (Grover only halves their security). |

NIST also runs an *additional signature* on-ramp (e.g. MAYO, HAWK, SQIsign). We watch it,
but this plan only relies on algorithms that are already standardised.

### 2.1 Lattice hardness risk (reports from late November 2026)

Press reports from 30 Nov 2026 (The Guardian, Reuters, WIRED; summarised at
clashreport.com) say Anthropic will publish a **quantum** algorithm against ML-KEM. A paper
title circulating online mentions "quasi-polynomial quantum algorithms" for "small-rank
module lattices". **At the time of writing nothing has been published or confirmed.**
Reportedly the attack still needs a large quantum computer, and the reports do not
mention RSA or classical attacks. The same reports say the NSA advised an immediate move
to post-quantum cryptography on 2 Dec 2026.

What this means for BitShares (our own analysis, to be checked against the paper):

- ML-KEM, **ML-DSA** and FN-DSA all rest on structured (module / NTRU) lattices of small
  rank. If the result holds, they may resist a CRQC no better than secp256k1 does.
  A plan built only on lattices would then protect nothing against the threat it is
  meant to address.
- **SLH-DSA (FIPS 205)** relies only on the security of hash functions and is not affected.
  **HQC** (code-based; NIST standard pending) is not lattice-based either.
- Combining ECDSA with a lattice scheme ("hybrid") only protects against a *classical*
  break of the lattice scheme. It adds nothing against a quantum attack that breaks
  both.

Consequences for this plan (already reflected below):

1. **Mix assumption families.** SLH-DSA becomes the anchor for every authority that
   controls funds or consensus (owner, witness, committee). Lattice schemes are an
   optional efficiency layer, not the only protection.
2. **Crypto-agility is mandatory.** The scheme byte in key commitments (§5.2) and in
   `pq_signature` lets the chain disable a single scheme by hardfork without touching
   accounts that use others. The node has a switch, `disabled_pq_schemes`, as a chain
   parameter.
3. **Memo KEM:** combine ECDH + ML-KEM-768, and add HQC as soon as NIST finalises it. Memos
   are not consensus-critical, so they can be upgraded at any time.
4. **Decision gate G0** (Phase 0): once the paper and NIST's response are published,
   confirm or revise the lattice defaults. fc implements both families anyway, so the gate
   does not block work.

### Algorithm choices

| Use | Default | Optional / later |
|---|---|---|
| Active-authority transaction signatures | **SLH-DSA-SHA2-128s**, or a 2-of-2 authority SLH-DSA + ML-DSA-44 | ML-DSA-44 alone only if gate G0 clears lattices (smaller and faster) |
| Owner authority / cold storage | **SLH-DSA-SHA2-128s** (hash-based only) | — |
| Witness block signing | **SLH-DSA-SHA2-128f** (fast signing, fits the 3 s block interval) | ML-DSA-65 / FN-DSA-512 if G0 clears lattices |
| Committee member accounts | **SLH-DSA-SHA2-128s** | — |
| P2P node identity | ML-DSA-44 (not consensus-critical; easy to swap) | SLH-DSA-128f |
| Memo encryption | **ECDH + ML-KEM-768**, plus HQC once standardised | — |
| P2P key exchange | **ECDH + ML-KEM-768**, plus HQC once standardised | — |
| Hashing / KDF | SHA-256, SHA-512, HKDF-SHA-256 (FIPS 180-4 / SP 800-56C) | SHA3-256 (FIPS 202) for new key commitments |
| Symmetric encryption | AES-256 (unchanged) | AES-256-GCM instead of CBC for new formats |

SLH-DSA has tiny public keys (32 bytes), so it needs no key registry. The cost is large
signatures and slow signing for the "s" variants (well under a second on modern
hardware; fine for user transactions, too slow for block production, hence "f" for
witnesses).

Size reference (bytes):

| Scheme | Public key | Signature / ciphertext |
|---|---|---|
| secp256k1 (today) | 33 | 65 |
| ML-DSA-44 | 1 312 | 2 420 |
| ML-DSA-65 | 1 952 | 3 309 |
| SLH-DSA-SHA2-128s | 32 | 7 856 |
| SLH-DSA-SHA2-128f | 32 | 17 088 |
| FN-DSA-512 (draft) | 897 | ~666 |
| ML-KEM-768 | 1 184 (enc. key) | 1 088 (ciphertext) |

## 3. Threat model specific to BitShares

1. **All account public keys are already public.** Owner, active and memo keys sit in plain
   text in the account authorities (`authority::key_auths`, `account_options::memo_key`).
   Unlike Bitcoin's unspent hashed addresses, *no* BitShares account is protected by
   hashing. A CRQC could derive the private key of every account and take over all funds,
   witness slots and committee votes. **This is the top risk.**
2. **Harvest now, decrypt later for memos.** `memo_data` is ECDH + AES-256
   (`libraries/protocol/memo.cpp`) and stays on chain forever. Everything recorded today can
   be decrypted once a CRQC exists. Fixing memos early is cheap and protects data from
   then on.
3. **Block production.** The witness `signing_key` (ECDSA) is public. Forged block
   signatures would let an attacker produce blocks for any witness.
4. **Confidential (blinded) transfers.** Pedersen commitments and range proofs
   (`fc::ecc::blind`, `range_proof_sign`) lose their *binding* property under a CRQC, so an
   attacker can open commitments to other values. `confidential_supply >= 0`
   (`chain/confidential_evaluator.cpp`) caps the damage at the blinded pool, but that pool
   can be drained. Stealth-address ECDH is broken as well.
5. **P2P layer.** `stcp_socket` uses ECDH; node identity uses a compact ECDSA signature over
   the shared secret (`net/node.cpp`). Impact: traffic privacy and peer impersonation. This
   is not consensus-critical.
6. **Hash-based features.** HTLC preimages using `ripemd160` / `hash160` (160 bit) drop to
   about 80-bit security against Grover's preimage search. SHA-256 HTLCs are fine. Block
   and transaction ids are `ripemd160`, which classical collision attacks already limit
   to ~80 bits. Low priority, but new formats should use 256-bit hashes.
7. **Unclaimed genesis balances / address authorities** (`balance_claim`, `address_auths`,
   `pts_address`). Only a hash of the key is public until the first claim. These keys are
   safe until used. After the ECDSA sunset, though, they can no longer be claimed at all
   (see §7.4).

## 4. Inventory: where quantum-vulnerable crypto lives

### bitshares-fc
- `include/fc/crypto/elliptic.hpp`, `src/crypto/elliptic_*.cpp`: `public_key`,
  `private_key`, `compact_signature` (65 bytes, **with key recovery**), `get_shared_secret`
  (ECDH), BIP32-style `extended_*_key`, `blind` / `range_proof_*`.
- `vendor/secp256k1-zkp` backend; OpenSSL backend (`openssl.cpp`).

### bitshares-core
- `protocol/types.hpp`: `public_key_type` (fixed 33-byte `key_data`),
  `signature_type = fc::ecc::compact_signature`.
- `protocol/transaction.cpp`: `signed_transaction::get_signature_keys()` **recovers** public
  keys from signatures. This assumption is everywhere (authority checks,
  `get_required_signatures`, `get_potential_signatures`, signature dedup).
- `protocol/block.hpp`: `signed_block_header::witness_signature`, `signee()` (recovery).
- `protocol/authority.hpp`: `key_auths`, `address_auths`.
- `protocol/account.hpp`: `account_options::memo_key`.
- `protocol/memo.cpp`: ECDH memo encryption.
- `protocol/confidential.hpp`, `chain/confidential_evaluator.cpp`: blinded transfers.
- `protocol/htlc.hpp`: `ripemd160` / `sha256` / `hash160` preimages.
- `chain/witness_object.hpp`, `protocol/witness.hpp`: witness `signing_key`.
- `net/stcp_socket.cpp`, `net/node.cpp`, `net/core_messages.hpp`: handshake, `hello_message`.
- `wallet/*`: key generation, brain-key derivation, memo handling, signing.
- `plugins/witness`, `plugins/debug_witness`: block signing.
- `app/database_api*`: key-related APIs.

## 5. Key design decisions

### 5.1 No public key recovery → signatures must name their key

ML-DSA, SLH-DSA and FN-DSA **do not support key recovery**. Every PQ signature must carry
the full public key or a reference to it:

```cpp
struct pq_signature {
   uint8_t                scheme;      // 1 = ML-DSA-44, 2 = ML-DSA-65, 3 = SLH-DSA-SHA2-128s, ...
   std::vector<char>      public_key;  // full key, or empty if referencing the on-chain key registry
   fc::sha256             key_hash;    // used when public_key is empty (§5.3)
   std::vector<char>      signature;
};
```

Verification hashes the key, matches it against the authority, and verifies the signature
over the existing `sig_digest(chain_id)` (SHA-256 of chain id + packed transaction). The
transaction digest itself does not change.

### 5.2 Keep `public_key_type` as 33 bytes: PQ *key commitments*

Making `public_key_type` variable-length would touch every serialized object, the database
indexes, `account_by_key` and all client libraries. Instead:

- A compressed secp256k1 key starts with `0x02` / `0x03`.
- A **PQ key commitment** is `scheme_byte (0x10 + scheme) || SHA3-256(pq_public_key)`.
  It is still 33 bytes and still fits in `key_auths`, `memo_key` and `signing_key`.
- Text form gets a distinct prefix, e.g. `BTSPQ…`, so old software never tries to parse it
  as an EC point.

Benefits: authorities, account objects, key-reference indexes and most APIs work unchanged.
Weighted multi-key authorities give **hybrid policies for free**: `key_auths = {ecdsa: 1,
mldsa: 1}` with `weight_threshold = 2` requires both signatures; threshold 1 accepts either.

Code that turns `public_key_type` into `fc::ecc::public_key` (memo, stealth, wallet) must
check the type first. Turning a commitment into an EC key must fail cleanly.

### 5.3 Optional on-chain PQ key registry (bandwidth)

An ML-DSA-44 signature plus its key is about 3.7 kB. A new `pq_key_register_operation`
stores the full key once, indexed by its commitment. Later signatures then only carry
`key_hash` (~2.4 kB per signature). This should be priced so that storing a key once is
cheaper than repeating it across many transactions.

### 5.4 Wire format: versioned transactions and blocks

`signed_transaction::signatures` is a `vector<compact_signature>` outside the signed digest,
so PQ signatures cannot go into `extensions` (which are signed). After the hardfork:

- Add `signed_transaction_v2` with `vector<signature_variant> signatures`, where
  `signature_variant = static_variant<compact_signature, pq_signature>`.
- Add new P2P message types `trx_message_v2` / `block_message_v2`. The old types stay for
  syncing and replaying historical blocks.
- Block header: `witness_signature` stays for history. A v2 block carries a `pq_signature`
  from the witness. During the hybrid phase it carries both.

### 5.5 Fees and resource limits

Today, signature bytes are mostly free (fees are per operation). PQ signatures are
40–120× larger, so:

- Add chain parameters `max_pq_signatures_per_trx` and a per-kilobyte fee on signature
  bytes. The committee sets these.
- Revisit `maximum_block_size` and `GRAPHENE_MAX_MESSAGE_SIZE`. 2 MB today holds about
  250 single-signature SLH-DSA-128s transactions (~80 TPS) or 500–800 ML-DSA-44
  transactions per block. Raising the limit to 4–8 MB is likely needed if SLH-DSA stays
  the default.
- Benchmark: ML-DSA verification is faster than secp256k1 recovery, while SLH-DSA
  verification is slower. Signature caching (`precomputable_transaction`) still applies.

### 5.6 Implementation backend for fc (consensus-critical)

- **OpenSSL ≥ 3.5** (fc already links OpenSSL) ships ML-KEM, ML-DSA and SLH-DSA natively.
  It is the preferred backend for wallets and P2P.
- For **consensus verification**, pin one implementation so a library upgrade can never
  split the chain. Options: vendor PQ Code Package (`mldsa-native`, `mlkem-native`) or
  PQClean / liboqs at a fixed commit under `vendor/`, the same way `secp256k1-zkp` is
  vendored today.
- Required tests: the NIST ACVP / KAT vectors for every parameter set, plus a cross-check
  that the vendored and OpenSSL implementations give identical results (like
  `tests/crypto/ecc_test.cpp` does for ECC).
- Only use the **pure** variants (no pre-hash HashML-DSA), with an empty context string
  and the existing domain-separated `sig_digest` as the message.

### 5.7 Deterministic key derivation (wallets)

FIPS 204 / 205 key generation is deterministic from a seed (ξ for ML-DSA). Derive it as
`HKDF-SHA-256(brain_key_or_master_seed, "BTS-PQ/" || scheme || "/" || role || "/" || index)`.
PQ schemes have **no public (non-hardened) derivation**, so watch-only wallets need the
explicit public keys or commitments.

## 6. Phased roadmap (aligned with NIST IR 8547)

| Phase | Target | Consensus change | Content |
|---|---|---|---|
| **0 — Preparation** | Q1 2027 | none | Sign off this plan; write the BSIPs (signatures, memos, P2P, sunset); benchmarks; choose the backend; set up a PQ testnet. **Gate G0:** review the published lattice result and NIST's response (§2.1). |
| **1 — fc crypto layer** | Q1–Q3 2027 (SLH-DSA first) | none | `fc::pq` namespace: ML-DSA, SLH-DSA, ML-KEM, an algorithm-agile `pq_public_key` / `pq_private_key` / `pq_signature`, KAT tests, fuzzing, constant-time review. |
| **2 — Non-consensus** | late 2027 | none | Hybrid P2P handshake (ECDH + ML-KEM-768, ML-DSA node identity) negotiated by protocol version; wallet support for PQ keys and offline signing; API support for commitments. |
| **3 — HF-PQ1 "enable"** | 2028 | **hardfork** | PQ key commitments valid in authorities, `memo_key` and `signing_key`; v2 transactions and blocks; `pq_key_register`; hybrid PQ memos; new fee parameters; HTLC with SHA-256 / SHA3-256 only for new contracts. ECDSA is still fully valid. |
| **4 — Migration campaign** | 2028–2030 | none | Witnesses and committee members migrate first (hybrid authorities). Then gateways, exchanges and large holders. Reference UI, `bitsharesjs`, `python-bitshares` and other libraries ship PQ support. Public dashboard of the share of accounts and stake under PQ-protected authorities. Fee discount for authority updates that add PQ keys. |
| **5 — HF-PQ2 "require"** | **≤ 2030** (NIST deprecation) | **hardfork** | New accounts and authority updates must include a PQ key in owner and active. Witnesses must sign blocks with PQ. New blinded / stealth operations are disabled; remaining blinded balances can only be withdrawn to transparent balances. Pure ECDH memos are rejected. |
| **6 — HF-PQ3 "sunset"** | committee decision, **≤ 2033** (well before NIST's 2035 cut-off), or earlier in an emergency | **hardfork** | ECDSA signatures are no longer accepted for authorization. Authorities left with only ECDSA keys are frozen. Recovery is handled as in §7.4. |

### Accelerated track

Given the NSA's reported call for an immediate move (Dec 2026) and the uncertainty about
lattices, the critical path is **SLH-DSA first**: it is fully standardised, has no
unresolved hardness questions and is simple to implement. If the committee chooses to,
HF-PQ1 can ship with SLH-DSA alone as early as **late 2027 / early 2028**, with ML-DSA and
the memo KEM following in a later hardfork.

### Emergency path

If a CRQC appears sooner than expected, *HF-PQ3* must be deployable fast. Keep the sunset
code merged, tested and audited behind a hardfork time that is not yet set, so the
committee and witnesses only need to agree on a date.

## 7. Workstreams in detail

### 7.1 bitshares-fc
1. `include/fc/crypto/pq.hpp`: scheme enum, key and signature classes, `sign`, `verify`,
   `keygen_from_seed`, ML-KEM `encaps` / `decaps`, plus a hybrid KEM combiner following
   SP 800-227 (ECDH secret ‖ ML-KEM secret → KDF).
2. CMake option `FC_PQ_IMPL={vendored,openssl}`; a vendored copy is mandatory for nodes.
3. Reflection and serialization (`FC_REFLECT`, `fc::raw::pack`) for the new types, with
   size limits enforced during unpacking (DoS protection).
4. Tests: ACVP / KAT vectors, round trips, malformed-input tests, fuzz targets, and
   benchmarks in `tests/`.
5. Keep `fc::ecc` unchanged for history replay.

### 7.2 bitshares-core: protocol and chain
1. `public_key_type`: classification helpers (`is_ecdsa()`, `is_pq_commitment()`,
   `scheme()`), base58 `BTSPQ` prefix, validation.
2. `pq_signature`, `signature_variant`, `signed_transaction_v2`; a replacement for
   `get_signature_keys()` that returns the *verified* keys (commitments) instead of
   recovered ones; update `verify_authority`.
3. `signed_block_header` v2 with a PQ witness signature; `validate_signee()` for commitments.
4. `pq_key_register_operation` + evaluator + index.
5. Memo v2: `{ from, to, kem_ciphertext, nonce, aes_gcm_ciphertext }`. The recipient's ML-KEM
   key is published in `account_options.extensions` (`memo_pq_key`); hybrid with ECDH until
   HF-PQ2.
6. Hardfork files `hardfork.d/PQ1.hf`, `PQ2.hf`, `PQ3.hf`, with `HARDFORK_PQ*_TIME` checks in
   the evaluators, `_apply_block` and transaction validation.
7. Chain parameters (in extensions): `max_pq_signatures_per_trx`, `pq_signature_fee_per_kb`,
   `pq_key_register_fee`.
8. HTLC: from HF-PQ1 on, reject `ripemd160` / `hash160` for new HTLCs (add SHA3-256).
9. Confidential: changes needed for HF-PQ2 (block new blinding, allow withdrawals only).

### 7.3 bitshares-core: net, wallet, API, plugins
1. `stcp_socket`: hybrid KEM handshake; `hello_message` v2 with an ML-DSA node signature.
   Old peers keep working until HF-PQ2.
2. `cli_wallet`: `suggest_pq_brain_key`, `add_pq_key_to_authority`, `upgrade_account_to_pq`
   (one command that adds PQ owner, active and memo keys in hybrid mode), PQ memo
   encryption and decryption, and keys encrypted at rest with AES-256 (as today).
3. `database_api`: `get_required_signatures` / `get_potential_signatures` work with
   commitments; `get_pq_key(commitment)`; extend `get_key_references`.
4. Witness plugin: config option `pq-private-key`; sign blocks in hybrid mode.
5. Elasticsearch / ES-objects and history plugins: serialize the new types.

### 7.4 Accounts and balances that never migrate
- After HF-PQ3, authorities with only ECDSA keys are frozen, so funds can't be moved.
- **Unclaimed genesis balances and address authorities**: announce a claim deadline before
  HF-PQ3.
- Research item: a PQ-safe recovery path where the owner proves, with a hash-based
  (STARK-style) zero-knowledge proof, knowledge of the brain key or seed that produced the
  ECDSA key, and installs a PQ authority that way. This only works for keys derived by
  hashing (BitShares brain keys are).
- The committee decides what happens to frozen funds (they stay frozen; no confiscation
  is proposed).

## 8. Testing and assurance
- Unit tests for each scheme and each hardfork boundary (before / at / after
  `HARDFORK_PQ*_TIME`), following the existing `tests/tests/*_hardfork_tests.cpp` style.
- Replay of the full mainnet chain with the new binaries (history must validate unchanged).
- Long-running public PQ testnet with mixed ECDSA / hybrid / PQ-only accounts.
- Load tests at maximum block size with PQ transactions.
- External audits: the fc PQ integration (side channels, serialization), consensus changes,
  wallet key derivation.
- Interop tests against at least one independent client library (JS or Python).

## 9. Governance and communication
- One BSIP per hardfork (PQ1, PQ2, PQ3), plus one informational BSIP for this plan.
- Committee votes on the fee parameters; witnesses signal readiness before each hardfork.
- Migration guides for users, exchanges, gateways and witnesses; wallet UI warnings for
  ECDSA-only accounts from HF-PQ1 on.
- Publish migration progress metrics regularly.

## 10. Open questions
1. Outcome of gate G0: do lattice schemes (ML-DSA, ML-KEM, FN-DSA) stay in the plan, and
   for which roles?
2. Block size and fees if SLH-DSA stays the default for user transactions.
3. Memo encryption until HQC is standardised: is ECDH + ML-KEM acceptable as an interim,
   given the harvest-now-decrypt-later risk?
4. Exact HF-PQ3 date, and a measurable threshold that triggers it (e.g. ≥ 95 % of stake
   migrated, or credible CRQC progress).
5. Confidential transfers: deprecate for good, or replace later with a PQ-secure design
   (e.g. lattice- or hash-based commitments)?
6. Block and transaction ids: move from `ripemd160` to a 256-bit hash in v2 formats?
