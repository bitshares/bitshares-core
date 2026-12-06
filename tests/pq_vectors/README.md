# BitShares post-quantum test vectors

Test vectors for client libraries, exchanges and other integrators that implement v2
transactions, post-quantum key commitments or memo v2 (plan `POST_QUANTUM_MIGRATION.md`
section 8.4, BSIPs PQ-A and PQ-E in `bsip-drafts/`). `chain_test -t pq_vector_tests` checks
the file against the node's own implementation.

`bitshares_pq_vectors.json` uses a test chain id, `SHA-256("BTS-PQ-VECTORS/chain-id")`.
Hex strings are lowercase. `packed_hex` is the canonical binary serialization (`fc::raw`).

## `deterministic`: recompute these exactly

- `commitments`: one entry per supported signature scheme. `seed` is the 32-byte key
  generation seed, `SHA-256("BTS-PQ-VECTORS/" || scheme name)`. `public_key` is the key
  generated from it: FIPS 204 `ML-DSA.KeyGen_internal(seed)` for ML-DSA; for SLH-DSA,
  `HKDF-SHA-512(ikm = seed, salt empty, info = "BTS-PQ/SLH-DSA-KEYGEN/" || scheme name)`
  gives 3n bytes `SK.seed || SK.prf || PK.seed` for FIPS 205 `slh_keygen_internal`.
  The memo key derivation is documented in bitshares-fc `POST_QUANTUM.md`
  (`fc::pq::hybrid::private_key::derive`). `commitment_hex` is the 33-byte
  `public_key_type`, `(0x10 + scheme id) || SHA3-256(public key)`, and `commitment_text` is
  its text form.
- `transaction`: a transfer as JSON, its packed form, its id and the v2 signature digest
  `SHA-256(chain_id || "BTS-TX/v2" || packed transaction)`.
- `hybrid_kem`: the memo key derived from `master_seed` with role `memo`, index 0, its
  commitment, and an encapsulation with fixed randomness (`ecdh_ephemeral_secret`,
  `mlkem_m`): the component ciphertexts and the 64-byte key K. AES-256-GCM uses
  `K[0..32)` as key and `K[32..44)` as nonce.

## `randomized`: check these by verification

Post-quantum signatures are hedged (randomized), and sealing uses fresh randomness, so these
values differ every time they are generated.

- `signed_transaction_v2`: the transaction above, signed with secp256k1 (key
  `SHA-256("BTS-PQ-VECTORS/secp256k1")`), ML-DSA-65 and SLH-DSA-SHA2-128f (keys from
  `commitments`). Verifying the signatures over the v2 digest must yield exactly these three
  keys: the secp256k1 public key and the two commitments.
- `memo_v2`: a memo from the key with index 1 to the key with index 0. Decrypting it with the
  recipient key must yield `plaintext`; `aad_hex` is
  `"BTS-MEMO-v2" || chain_id || from || to`.

To regenerate the randomized part (and rewrite the file), run
`GRAPHENE_PQ_VECTORS_WRITE=1 chain_test -t pq_vector_tests`. The deterministic part must not
change; if it does, the protocol format has changed.
