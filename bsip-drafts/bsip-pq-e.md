    BSIP: TBD (PQ-E)
    Title: Memo v2 with a hybrid KEM, HTLC v2, and an on-chain key registry
    Authors: pi314x
    Status: Draft
    Type: Protocol
    Created: 2026-12-05
    Discussion: TBD
    Requires: PQ-A
    Hardfork: HF-PQ1b

# Abstract

Memos today are encrypted with secp256k1-ECDH and AES. Everything recorded now becomes
readable once a CRQC exists ("harvest now, decrypt later"). Memo v2 encrypts with a hybrid
KEM that combines secp256k1-ECDH (until the sunset), ML-KEM-1024 (FIPS 203) and, once NIST
publishes the standard, HQC-128. The result is secure as long as any one component holds.
HTLC v2 restricts preimage hashes to 256-bit functions. An on-chain registry of lattice
public keys lets signatures refer to a registered key instead of carrying it, which makes a
light-profile transfer about a third smaller.

# Motivation

- `memo_data` uses `fc::ecc::private_key::get_shared_secret` (ECDH) and AES-256-CBC with a
  32-bit checksum. It offers no protection against a future CRQC.
- The legacy ECDH code path uses a variable-time scalar multiplication with the secret
  scalar (measured in bitshares-fc's `pq_timing_test`); v2 uses a constant-time ladder.
- HTLC v1 allows `ripemd160` and `hash160` (160 bits), which give only 80 bits against
  quantum collision search.
- Every PQ signature carries its full public key (BSIP PQ-A section 4). For ML-DSA-65 that
  is 1,952 bytes, 37 % of a light-profile transfer. The block size load test (plan §7.4)
  measured 5,311 bytes per light transfer and 13,206 bytes per dual transfer.

# Specification

## 1. Memo keys

- Account option extension `memo_pq_key`: a hybrid public key
  `{ ecdh: optional<secp256k1 compressed point>, mlkem: ML-KEM-1024 encapsulation key
  (1568 bytes) }`, extensible with HQC.
- Serialization: `count (1 byte, 1 or 2)`, then per component in ascending id order:
  `id (1 byte) ‖ key bytes (fixed size per id)`.
- Component ids: `1` = secp256k1-ECDH (33-byte key, 33-byte ciphertext = ephemeral public
  key), `2` = ML-KEM-1024 (1568 / 1568 bytes), `3` = HQC-128 (**reserved**; sizes fixed when
  FIPS 207 is final). ML-KEM-1024 is **mandatory**; ECDH is optional and removed at the
  sunset.
- Encapsulation keys MUST pass the FIPS 203 input checks (modulus check) before use.
- Changing `memo_pq_key` is a spending-power change under PQ-C §2 (48 h delay), like
  `memo_key`.

## 2. Key combiner (SP 800-227 / SP 800-56C)

```
recipient_commitment = SHA3-256("BTS-KEM-v2/PK" ‖ [id ‖ pk] for each component in id order)
K = HKDF-SHA-512(salt = empty,
                 IKM  = ss_1 ‖ ss_2 ‖ ... (component order),
                 info = "BTS-KEM-v2" ‖ [id ‖ ct] for each component ‖ recipient_commitment,
                 L    = 64)
```

- `ss` for ECDH = SHA-512 of the x-coordinate of the shared point (64 bytes), computed in
  constant time; ML-KEM `ss` = the 32-byte FIPS 203 shared secret.
- Encryption: AES-256-GCM, key = `K[0..32)`, nonce = `K[32..44)`, 16-byte tag. The key is
  fresh for every message, so the derived nonce is never reused.

## 3. `memo_data_v2`

```
memo_data_v2 {
   from            : 32 bytes, commitment of the sender's memo_pq_key (zero if none)
   to              : 32 bytes, commitment of the recipient's memo_pq_key
   kem_ciphertexts : count (1 byte, 1..3) ‖ [id (1 byte) ‖ ct (fixed size)] strictly ascending, unique ids
   ciphertext      : canonical varint length (< MAX_ARRAY_ALLOC_SIZE) ‖ bytes
   tag             : 16 bytes
}
```

- `memo_data_v2` is carried in the extension `memo_v2` of `transfer_operation`. The former
  `extensions_type` fields of `transfer_operation` and `account_options` become
  `extension<ext>` types whose first member is `null_ext` (`optional<void_t>`), so that any
  historical encoding (empty, or one `void_t` entry) parses and re-serializes unchanged.
- Consensus checks: `to` equals the commitment of the recipient's current `memo_pq_key`,
  and the KEM components are exactly the components of that key (no downgrade).
- Unlike v1, a v2 memo can only be decrypted by the recipient.

- AAD: `"BTS-MEMO-v2" ‖ chain_id ‖ from_commitment ‖ to_commitment` *(where the
  commitments are the sender's and recipient's `memo_pq_key` commitments)*.
- Parsers MUST reject: unknown or duplicate ids, non-ascending order, wrong sizes,
  non-canonical (overlong) varints, a missing ML-KEM component, and sizes above the limits,
  before allocating.
- The plaintext is the memo text, with no extra checksum (GCM authenticates it).
- The set of components is listed explicitly, so ECDH can be dropped at the sunset and HQC
  added later without another memo version.
- A transaction may carry `memo_data` (v1) or `memo_data_v2`, not both. From HF-PQ2 only v2
  is accepted for new memos (PQ-F).
- Fee: memo bytes are charged per kB as today.

## 4. HTLC v2

- `htlc_create_operation` v2 accepts only `sha256` and `sha3_256` preimage hashes.
- HTLC v1 hash types (`ripemd160`, `sha1`, `hash160`) cannot be created after HF-PQ2;
  existing HTLCs can still be redeemed or expire.

## 5. Privacy notice

Wallets MUST tell users plainly that every ECDH memo already on chain will become readable
to whoever operates a CRQC, and SHOULD recommend sending sensitive data off chain.

## 6. On-chain key registry

- `pq_key_register_operation { asset fee; account_id_type payer; fc::pq::public_key key;
  extensions_type extensions; }`. Anyone may register any key; the payer pays the fee.
- Only lattice schemes are accepted (ML-DSA-65, ML-DSA-87; FN-DSA once added). SLH-DSA
  public keys are 32–64 bytes, so a reference would save nothing. The key size MUST match
  the scheme, and this is checked before anything is allocated.
- The chain stores a `pq_key_object` (scheme, public key, commitment
  `pq_commitment_key(key)`), with a unique index on the commitment. Registering a key that
  is already registered fails.
- Entries are permanent. Historical transactions that refer to a key must validate again
  on replay, so a key can never be removed.
- **Reference:** a `pq_signature` refers to a registered key with the extension
  `key_ref = <33-byte commitment>`. Its `public_key` then carries only the scheme, with no
  key bytes. The verifier loads the key by its commitment and checks that the scheme
  matches. A signature with `key_ref` and key bytes at the same time is invalid.
- A reference may only point to a key registered in an **earlier block** than the
  transaction that uses it. The key is then fixed state when `database::precompute_parallel`
  verifies signatures in worker threads, and when the mempool checks the transaction.
  A reference to an unknown key makes the transaction invalid. Because it depends on chain
  state, it is not a cryptographic failure, and peers are not disconnected for it (plan
  §6.7).
- The transaction id and the v2 signature digest do not cover signatures. A reference
  therefore changes neither, and wallets can choose per signature whether to send the key
  or a reference.
- **Fee:** chain parameter `pq_key_register_fee` (`chain_parameters::ext`), charged per
  registration. It pays for permanent state, so it SHOULD be clearly higher than the fee
  for carrying the key once in a transaction. The value is a committee decision. Whether a
  signature with a reference pays a lower signature fee (PQ-A section 7) is an open
  decision (`BLOCKERS.md`): under the fee per signature and scheme, it pays the same as one
  that carries its key.
- **Size effect:** a reference costs 33 bytes plus the extension tag instead of 1,952
  bytes. A light transfer drops from 5,311 to about 3,390 bytes (−36 %), and a dual
  transfer from 13,206 to about 11,290 bytes (−15 %).

# Rationale

- **Hybrid:** ECDH protects against an implementation or design flaw in ML-KEM in the
  near term; ML-KEM protects against Shor; HQC (code-based) protects against a lattice
  break.
- **HQC-128, not HQC-256:** its job is to cover a lattice break; ML-KEM-1024 already
  provides category 5. HQC-256 would add about 20 kB to every memo.
- **Recipient commitment in `info`:** binds the key to the intended recipient and the exact
  ciphertexts, so components cannot be swapped or stripped (downgrade protection).
- **Key registry by commitment, not by object id:** the commitment is already what
  authorities contain. It is independent of object numbering and needs no extra lookup to
  match the authority. It costs about 30 bytes more than an object id.
- **Registered keys only from an earlier block:** this keeps signature verification free of
  same-block ordering, so blocks can still be pre-verified in parallel.
- **Why not earlier:** PQ-A deferred the registry under the complexity budget until
  measurements demanded it. The load test showed that the public key is over a third of a
  light transfer.

# Backwards compatibility

v1 memos stay valid and readable. Accounts without `memo_pq_key` receive v1 memos until
HF-PQ2.

# Test cases

- Round trip with ECDH + ML-KEM and with ML-KEM only.
- Independent recomputation of the combiner; pinned known-answer test (bitshares-fc
  `pq_tests`, digest `9fdb787d…b253`).
- Downgrade and malformed input: missing ML-KEM, duplicate id, wrong order, wrong size,
  overlong varint, modified tag, modified AAD.
- Fuzz targets: `fuzz_hybrid_open`, `fuzz_mlkem_decaps_diff`, `fuzz_pq_unpack`.
- HTLC v2: v1 hash types rejected after HF-PQ2.
- Key registry: registration before, at and after the hardfork; duplicate key; SLH-DSA and
  wrong-size keys rejected; a reference to a key registered in the same block rejected and
  accepted one block later; `key_ref` together with key bytes rejected; unknown reference
  rejected without disconnecting the peer; replay of a chain that uses references;
  parallel pre-verification with references; fuzz target for the new extension.

# Reference implementation status

`fc::pq::hybrid` implements sections 1–3 (public keys, combiner, `seal` / `open`, strict
serialization, constant-time ECDH), with tests, fuzz targets and timing tests. The cli
wallet exposes it as `pq_encrypt_message` / `pq_decrypt_message` for off-chain messages
(Phase 2). HQC waits for the NIST standard: as of December 2026 NIST has selected HQC
(March 2025) but has not yet published the draft standard.

bitshares-core implements sections 1–3 for `transfer_operation`, gated by HF-PQ1 until
HF-PQ1b is scheduled: `account_options` extension `memo_pq_key`, `transfer_operation`
extension `memo_v2`, consensus checks, the PQ-C delay for memo key changes, CLI wallet
`pq_set_memo_key` / `pq_transfer` / `pq_read_memo`, and `chain_test/pq_memo_tests`. The
extension `memo_v2` (same checks: encrypted to the recipient's current `memo_pq_key` with
exactly its components) also exists on `override_transfer_operation` (recipient `to`),
`asset_issue_operation` (recipient `issue_to_account`) and in the additional options of
`htlc_create_operation` (recipient `to`). `withdraw_permission_claim_operation` has no
extension point, so withdrawal claims carry no memo after HF-PQ2.

Section 4 (HTLC v2):
- `htlc_hash` gains `htlc_algo_sha3_256` (variant index 4; 32 bytes, computed with
  `fc::pq::sha3_256`). It is accepted from HF-PQ1, also inside proposals.
- After HF-PQ2 only `sha256` and `sha3_256` preimage hashes can be created (PQ-F section 1.4).
- CLI wallet `htlc_create` accepts the algorithm name `SHA3-256`. `pq_issue_asset` and
  `pq_htlc_create` attach a memo v2, and `pq_read_memo` reads it.
- Tests: `chain_test/pq_memo_tests/htlc_v2_sha3_256` and `pq_sunset_tests/memo_and_htlc_rules`.

Section 6 (key registry): not implemented yet (`TASKS.md`, task 8).

# Copyright

This document is placed in the public domain.
