    BSIP: TBD (PQ-A)
    Title: Post-quantum keys, signatures, v2 transactions and blocks
    Authors: pi314x
    Status: Draft
    Type: Protocol
    Created: 2026-12-05
    Discussion: TBD
    Requires: PQ-0
    Hardfork: HF-PQ1

# Abstract

This BSIP adds NIST post-quantum signatures (ML-DSA, FIPS 204; SLH-DSA, FIPS 205) to
BitShares authorities. Keys are referenced on chain by 33-byte commitments, so authorities,
account objects and key indexes keep their layout. Signatures carry their public key,
because PQ schemes have no key recovery. New v2 transaction and block formats segregate
signatures from the signed content, allow larger signature payloads and use SHA-256 ids.
Dual-family authorities (lattice **and** hash-based) become possible; they are required only
later, by PQ-F.

# Motivation

`signed_transaction` stores 65-byte compact ECDSA signatures and finds the signing keys by
public-key recovery (`get_signature_keys()`). Neither works for ML-DSA or SLH-DSA, whose keys
and signatures are 32 bytes to 30 kB in size. The default `maximum_transaction_size` of
2048 bytes would reject every PQ-signed transaction (plan §6.10). Block and transaction ids
use 160-bit `ripemd160`.

# Specification

## 1. Scheme identifiers

| Id | Scheme | Family | Public key | Signature |
|---|---|---|---|---|
| 1 | ML-DSA-65 | lattice | 1 952 | 3 309 |
| 2 | ML-DSA-87 | lattice | 2 592 | 4 627 |
| 3 | SLH-DSA-SHA2-128s | hash | 32 | 7 856 |
| 4 | SLH-DSA-SHA2-128f | hash | 32 | 17 088 |
| 5 | SLH-DSA-SHA2-192s | hash | 48 | 16 224 |
| 6 | SLH-DSA-SHAKE-256s | hash | 64 | 29 792 |

Id 0 is invalid. Ids 7–15 are reserved (e.g. FN-DSA once FIPS 206 is final). Ids are never
reused. Sizes are exact; any other length MUST be rejected during deserialization, before
memory is allocated for it.

Signing uses the **pure** variants with an **empty context string**, never the pre-hash
variants. ML-DSA signing SHOULD use the hedged mode (FIPS 204 default). The message is the
existing domain-separated `sig_digest(chain_id)` (32 bytes) of the v2 transaction.

## 2. Key commitments

`public_key_type` stays 33 bytes:

```
commitment = (0x10 + scheme_id) ‖ SHA3-256(pq_public_key)
```

Compressed secp256k1 keys keep their `0x02` / `0x03` prefix, so the first byte tells the two
apart. The base58 text form uses the prefix `BTSPQ` (testnets: the chain's address prefix
followed by `PQ`), followed by the same payload as legacy keys (4-byte RIPEMD-160 checksum
and the 33 bytes). Parsers try the `PQ` form first and fall back to the legacy form. The two
cannot be confused: the payload always takes 50 or 51 base58 characters, so a legacy string
whose base58 part starts with `PQ` leaves at most 49 characters, too few for the payload.
The legacy text form of commitment bytes is still accepted as input. Code that converts `public_key_type` into an EC point MUST check the
prefix first and fail with a clear error for commitments.

## 3. `pq_signature`

```cpp
struct pq_signature {
   fc::pq::public_key public_key;  // scheme byte, varint length, exact-size key
   fc::pq::signature  signature;   // scheme byte, varint length, exact-size signature
   extensions_type    extensions;  // MUST be empty under HF-PQ1
};
```

The scheme is encoded in both fields and MUST be the same. Deserialization rejects an
unknown scheme or a length other than the scheme's exact size before allocating memory.

A `pq_signature` provides the key `commitment(scheme, public_key)` if, and only if:
1. the scheme id is known and not in `disabled_pq_schemes` (PQ-B);
2. both sizes are exact;
3. **both** pinned verifiers (the vendored PQ Code Package implementation and the pinned
   OpenSSL 3.5.10 build) accept the signature. If they disagree, the signature provides no
   key, the node increments a disagreement counter and logs the input. Block production
   continues.

Upgrading either verifier is a coordinated, hardfork-style release.

## 4. v2 transactions

```cpp
typedef static_variant<signature_type /* compact ECDSA */, pq_signature> any_signature;

struct signed_transaction_v2 : transaction {
   std::vector<any_signature> signatures;
};
```

- **Transaction id:** `SHA-256(pack(transaction))`, i.e. over the transaction **without**
  signatures (segregated signatures).
- **Signature digest:** `SHA-256(chain_id ‖ "BTS-TX/v2" ‖ pack(transaction))`. The domain
  string keeps v1 and v2 apart, so a v1 signature can never be replayed as v2 and vice versa,
  without changing the layout of `transaction`. (An earlier draft used an extension tag in
  the transaction; the domain string gives the same separation with less code.)
- **Size limits:** `maximum_transaction_size` is split into
  `maximum_transaction_payload_size` (default 2048, operations etc.) and
  `maximum_transaction_signature_size` (default 65 536). `max_pq_signatures_per_trx`
  (default 16, a committee parameter) limits the count independently.
- **Key collection:** ECDSA entries are recovered as today; PQ entries provide their
  commitment as above. A PQ signature that does not verify, or whose scheme is disabled,
  makes the transaction invalid. Duplicate detection ("Duplicate Signature detected") and the
  "unnecessary signature" check are performed on the provided keys (commitments for PQ).
- **Verification order** (DoS protection, plan §6.7): sizes, fee payer balance and
  commitment match against the required authorities first, then the ML-DSA signatures,
  then the SLH-DSA signatures. Verification uses the existing parallel pre-computation pool.
- v1 transactions stay valid until HF-PQ3 (PQ-F). After HF-PQ1 a node MUST accept both.

## 5. v2 blocks

- **Transactions in blocks:** a v2 transaction is stored in `signed_block::transactions` in the
  v1 layout with an empty `signatures` field. Its `any_signature` list is stored in the block
  header extension `v2_signatures`: a list of `{trx_in_block, signatures}`, strictly ordered
  by `trx_in_block`, each list non-empty, each index pointing at a transaction without v1
  signatures. A block with this extension before HF-PQ1 is invalid.
- Because the extension is part of the header, the witness signature and the **block id**
  cover the signatures; `transaction_merkle_root` keeps covering the transactions (now
  without the segregated signatures). The empty extension serializes as before (one zero
  byte), so all historical block ids stay the same, and its JSON form stays `[]`.
- **P2P:** new message type `trx_message_v2` (1002) carries `signed_transaction_v2`;
  `block_message` is unchanged. **API:** `broadcast_transaction_v2` and
  `broadcast_transaction_v2_synchronous`.
- `witness_object` gains `pq_signing_keys` (commitments, at most one per family), set with
  `witness_update_pq_keys_operation` (op 81; delayed 48 h like a signing key change, PQ-C §2).
  A witness with PQ signing keys MUST also sign the block with all of them whose scheme is
  not disabled (PQ-B §4). The signatures are stored in the header extension
  `pq_witness_signatures` and sign `SHA-256("BTS-BLOCK-PQ/v1" ‖ header without
  pq_witness_signatures)`; the ECDSA witness signature and the block id cover them. A block
  of a witness without PQ keys, or any block before HF-PQ1, MUST NOT carry the extension.
  Witness node option `pq-private-key = ["<scheme name>", "<seed hex>"]`; CLI wallet
  `pq_set_witness_signing_keys` and `pq_get_witness_key_config`.
- **Pruning:** keeping the signatures in the header means they cannot be pruned without
  changing block ids. This trades the pruning option of an earlier draft
  (`signature_merkle_root` plus a separate signature section) for a much smaller change to
  block storage, P2P and APIs. If pruning becomes necessary, a later hardfork can move the
  signatures out of the header behind a merkle root.
- `MAX_MESSAGE_SIZE` in `net/config.hpp` (2 MiB) is above the default `maximum_block_size`;
  raise both together if needed. The load test `performance_test -t pq_block_load_tests`
  measures full blocks at larger sizes and reports whether a block still fits the P2P
  message limit (plan §7.4).

## 6. Dual-family authorities

An authority is **dual-family** if no satisfying set of signatures consists of a single
family. Because enumerating satisfying subsets is exponential, the check is the following
linear sufficient condition, evaluated when an authority is set or updated:

- `W_lattice` = sum of the weights of lattice-family key commitments + weights of delegated
  accounts whose own authority (recursively up to `GRAPHENE_MAX_SIG_CHECK_DEPTH`) can be
  satisfied by lattice keys alone;
- `W_hash` likewise for hash-family keys;
- ECDSA keys count towards both (they belong to neither PQ family and are removed by PQ-F);
- the authority is dual-family if `W_lattice < weight_threshold` **and**
  `W_hash < weight_threshold`.

The same rule applies to custom authorities (BSIP 40) and special authorities. Under HF-PQ1
dual-family authorities are **allowed** but not required; PQ-F makes them mandatory.

## 7. Fees

The fee for signatures is added to the required fee of the transaction's **first
operation** and paid by its fee payer. It depends only on the number of signatures per
scheme (sizes are fixed), so it can be computed before signing:
`fee = Σ count(scheme) × pq_signature_fee(scheme)`. The parameters are capped by PQ-B.
`get_required_fees` accepts an optional list of expected schemes.

## 8. Confidential transfers

From HF-PQ1 on, operations that create new blinded balances (`transfer_to_blind`,
`blind_transfer`) are rejected, both when evaluated and inside new proposals. Withdrawing
existing balances with `transfer_from_blind` stays possible.

## 9. Chain parameters

A new `chain_parameters` extension `pq_options`, settable from HF-PQ1 on:

```cpp
struct pq_chain_options {
   pq_fee_parameters signature_fees;            // section 7: fee per scheme, default fee
   flat_set<uint8_t> disabled_pq_schemes;       // PQ-B section 1
   uint16_t          max_pq_signatures_per_trx = 16;
   uint32_t          maximum_transaction_signature_size = 65536;
};
```

Validation: known scheme ids only, fees between 0 and the maximum share supply, non-zero
limits, at most one family with disabled schemes (PQ-B section 2, rule 1). A committee
proposal that adds a hash-based id to `disabled_pq_schemes` is rejected when it is created
and again when it executes (PQ-B section 2, rule 2). The fee cap of PQ-B section 6 is not
enforced yet.

# Rationale

- **Commitments instead of full keys:** keep the 33-byte `public_key_type` and avoid
  touching every index and API. The full key is revealed only in signatures.
- **No key registry in HF-PQ1:** the full public key travels with every signature. The load
  test (plan §7.4) showed that the key is 37 % of a light transfer. The registry is
  therefore specified for HF-PQ1b in BSIP PQ-E §6. It uses the `extensions` field of
  `pq_signature`, which HF-PQ1 keeps empty.
- **Segregated signatures:** without them signatures can never be pruned, and PQ signatures
  are large.
- **Two verifiers, no halt:** a verifier bug becomes visible as a disagreement and costs at
  most one rejected signature, instead of a chain split or a halt.

# Backwards compatibility

- Historical blocks keep validating with v1 rules.
- `public_key_type` keeps its size; clients that parse keys see a new prefix and must handle
  it.
- Clients that build transactions keep working with v1 until HF-PQ3; to use PQ keys they need
  v2 support (reference implementation in fc, bindings planned for JS and Python).

# Test cases

- NIST ACVP vectors for every parameter set (`tests/crypto/pq_vectors` in bitshares-fc).
- Cross-check: every vector verified by both implementations.
- Commitment KATs: prefix byte and SHA3-256 for each scheme.
- Unit tests before / at / after `HARDFORK_PQ1_TIME`: v2 rejected before, accepted after;
  v1 still accepted after; v1 signature replayed as v2 rejected.
- Dual-family rule: weight combinations, recursive delegation, depth limit.
- Size limits: oversize key, signature or signature count rejected during deserialization.
- Fault-injection build: forced verifier disagreement makes the signature invalid.
- Fuzz targets for every new deserializer.

# Reference implementation status

`fc::pq` in bitshares-fc implements schemes 1–6, commitments, dual verification, the
disagreement counter, size-checked serialization of `pq_public_key` / `pq_signature`, ACVP
tests, fuzz targets and the fault-injection build. The wallet and API support of Phase 2 is
in bitshares-core.

bitshares-core implements, behind the placeholder `HARDFORK_PQ1_TIME` (2100-01-01, to be
replaced once a date is scheduled): commitments and their text form, `pq_signature`, the
dual-family check (section 6), the signature fee calculation (section 7), section 8 and the
chain parameters (section 9) and the protocol type `signed_transaction_v2` (section 4: v2
digest, key collection with limits and verification order, authority check), all with unit
tests. v2 transactions are wired into the chain (blocks, mempool, pop and fork switching,
signature fee and limits), P2P (`trx_message_v2`), the network broadcast API and the CLI
wallet (dual-family authority setup, online and offline v2 signing). Witness PQ signing keys
(section 5: `witness_update_pq_keys_operation`, block PQ signatures over
`signed_block_header::pq_digest()`, `pq-private-key` witness node option) are implemented and
tested in `chain_test/pq_witness_tests`; the PQ-B fee cap and fast path are described in PQ-B.
Blocks from the network and replayed blocks get their v2 signatures verified in parallel, in
the per-transaction workers of `database::precompute_parallel`, before they are applied.

# Copyright

This document is placed in the public domain.
