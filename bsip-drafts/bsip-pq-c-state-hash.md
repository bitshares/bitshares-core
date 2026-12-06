    BSIP: PQ-C-1 (draft, companion to PQ-C)
    Title: Canonical state hash for the history anchor
    Authors: BitShares contributors
    Status: Draft
    Type: Protocol
    Created: 2026-12-06

# Abstract

BSIP PQ-C section 6 anchors the v1 history in the first post-quantum signed block after
HF-PQ1. Two values go in: `v1_history_root` and `state_hash`. This companion specification
defines `state_hash`: a canonical serialization of the object database, the parts of the
state that are not identical on all nodes and so are excluded or normalized, and the
snapshot point.

# Motivation

`v1_history_root` lets a node check v1 blocks it receives, but it still has to replay them
to reach the current state. A state hash signed with post-quantum keys lets a node also
check a state it got some other way, such as a snapshot or a replay it does not fully
trust. Without a precise definition, nodes would compute different hashes and the anchor
block would split the network.

# Specification

## 1. What is hashed

The state is the set of objects in the protocol space (1.x.x) and the implementation space
(2.x.x), at the snapshot point (section 4), with these exceptions:

| Excluded | Reason |
| --- | --- |
| 1.11.x `operation_history` | Created by the account history and elasticsearch plugins |
| 2.7.x `transaction_history` | Created only when duplicate checks are not skipped, so replays differ |
| 2.9.x `account_history` (account transaction history) | Created by the same plugins |
| Every space above 2 (market history, plugin indexes) | Not consensus state |

Object types without a registered index, and empty indexes, contribute no entries.

Fields that are maintained by plugins or node options are normalized before hashing:

| Object | Field | Normalized to |
| --- | --- | --- |
| 2.6.x `account_statistics` | `most_recent_op`, `total_ops`, `removed_ops` (written by the account history and elasticsearch plugins) | zero |
| 1.6.x `witness` | `total_votes` of witnesses that are not in `active_witnesses` (updated only with the `track-standby-votes` node option) | zero |
| 1.5.x `committee_member` | `total_votes` of members that are not in `active_committee_members` (same option) | zero |

Worker vote totals are updated for every worker regardless of node options and are not
normalized.

### 1.1 Audit

The lists above come from an audit of everything that writes to spaces 1 and 2:

- Plugins: `account_history` and `elasticsearch` create 1.11 and 2.9 objects and write the
  three `account_statistics` fields; everything else they write is in their own spaces (4
  and 6). `market_history` writes only space 5 and `custom_operations` only space 7.
  `grouped_orders` and `api_helper_indexes` keep secondary indexes and create no objects.
  `es_objects`, `snapshot`, `delayed_node` and `witness` do not write chain objects.
  `debug_witness` can change any object, but only on debugging nodes, which are not
  expected to agree with the network.
- Node options: `track-standby-votes` (vote totals above).
- Skip flags: `skip_transaction_dupe_check` (set during replay) suppresses 2.7 objects. No
  other skip flag changes what is stored (`skip_undo_history_check` and the assert
  evaluator only check).

## 2. Encoding

```
state_hash = SHA3-256( "BTS-STATE/v1" || entry_1 || ... || entry_n || n )
entry      = space (1 byte) || type (1 byte) || instance (8 bytes, little endian)
             || size (4 bytes, little endian) || fc::raw::pack( normalized object )
```

- Entries are ordered by (space, type, instance). `n`, the number of entries, is 8 bytes,
  little endian, at the end, so the hash can be computed in a single pass.
- `fc::raw::pack` is the existing binary serialization of the reflected fields of each
  object (its `FC_REFLECT` member list, which includes the id), which nodes already rely on
  for consensus. Containers inside objects are ordered (`flat_map`, `flat_set`, `vector`
  built in a deterministic order), and no object holds floating point values, so the packing
  is deterministic.

## 3. Versioning

`pq_history_anchor` carries `state_hash` (`fc::sha256`) after `v1_history_root`, followed by
`extensions`. A state hash format that changes later gets a new domain string
(`BTS-STATE/v2`) and an extension member; the anchor block keeps the one it was produced
with. Until such a member is defined, `extensions` must be empty.

## 4. Snapshot point and timing

`state_hash` covers the state at the end of the last block before `HARDFORK_PQ1_TIME`.

- Every node computes it when it applies the first block whose timestamp is at or after
  `HARDFORK_PQ1_TIME`, before that block changes anything, and stores it in
  `dynamic_global_property_object::pq_state_hash`.
- The anchor block (the first block at or after HF-PQ1 whose producer has post-quantum
  signing keys, PQ-C section 6) carries the stored value, and its post-quantum witness
  signatures cover it. The anchor block may come later than the snapshot block when the
  first producers after HF-PQ1 have no post-quantum keys.
- If the anchor block is also the first block at or after HF-PQ1, its producer computes the
  hash from the head state while it generates the block, and reuses the result when it
  applies the block.
- The computation is synchronous and happens once. Nodes that take longer than a block
  interval fall behind briefly; they do not fork.

# Open questions

1. Measurements: the size of the serialized mainnet state and the hashing time on reference
   hardware, before HF-PQ1 is scheduled.
2. Whether a Merkle structure (per object type) is worth it. It would let light clients
   prove single objects against the anchor, at the cost of a larger specification.

# Reference implementation status

Implemented behind `HARDFORK_PQ1_TIME`:
- `database::compute_pq_state_hash()` (`libraries/chain/db_pq.cpp`), streaming SHA3-256
  through `fc::pq::sha3_256_encoder`.
- Snapshot and check in `database::apply_pq_history_anchor()`; block production in
  `database::_generate_block()`.

Tests (`chain_test/pq_history_anchor_tests`):
- `state_hash_snapshot_and_normalization`: the stored hash equals the hash of the last state
  before HF-PQ1, node-dependent objects and fields do not change it, consensus fields do.
- `state_hash_reference_vector`: an independent byte-by-byte construction of the encoding
  gives the same hash.
- `anchor_in_first_pq_signed_block`: the anchor carries the stored hash; a wrong
  `state_hash` or an unknown extension is rejected.

# Copyright

This document is placed in the public domain.
