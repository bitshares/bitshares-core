    BSIP: PQ-C-1 (draft, companion to PQ-C)
    Title: Canonical state hash for the history anchor
    Authors: BitShares contributors
    Status: Draft
    Type: Protocol
    Created: 2026-12-06

# Abstract

BSIP PQ-C section 6 anchors the v1 history in the first post-quantum signed block after
HF-PQ1. Two values go in: `v1_history_root`, which is implemented, and `state_hash`, which
needs a canonical serialization of the object database. This companion draft proposes that
serialization. It also lists the parts of today's state that are not identical on all
nodes and so must be excluded or normalized.

# Motivation

`v1_history_root` lets a node check v1 blocks it receives, but it still has to replay them
to reach the current state. A state hash signed with post-quantum keys lets a node also
check a state it got some other way, such as a snapshot or a replay it does not fully
trust. Without a precise definition, nodes would compute different hashes and the anchor
block would split the network.

# Specification (proposal)

## 1. What is hashed

The state is the set of objects in the protocol space (1.x.x) and the implementation space
(2.x.x), at the end of a fixed snapshot block (section 4), with these exceptions:

| Excluded | Reason |
| --- | --- |
| 1.11.x `operation_history` | Created by the account history and elasticsearch plugins; node-dependent |
| 2.9.x `account_history` (account transaction history) | Plugin objects |
| 1.9.x `custom`, 2.2.x `reserved0` | Unused |
| Every space above 2 (market history, plugin indexes) | Not consensus |

Fields that are maintained by plugins or node options are normalized before hashing:

| Object | Field | Normalized to |
| --- | --- | --- |
| 2.6.x `account_statistics` | `most_recent_op`, `total_ops`, `removed_ops` | zero |
| 1.6.x `witness`, 1.5.x `committee_member`, 1.14.x `worker` | vote totals of standby entries (they depend on the `track-standby-votes` node option) | zero for entries that are not active |

An audit of all object types against all plugins and node options must complete this
list before the draft can become final.

## 2. Encoding

```
state_hash = SHA3-256( "BTS-STATE/v1" || count || entry_1 || ... || entry_count )
entry      = space (1 byte) || type (1 byte) || instance (8 bytes, little endian)
             || size (4 bytes, little endian) || fc::raw::pack( normalized object )
```

- Entries are ordered by (space, type, instance). `count` is 8 bytes, little endian.
- `fc::raw::pack` is the existing binary serialization, which nodes already rely on for
  consensus. Containers inside objects are ordered (`flat_map`, `flat_set`), so the packing
  is deterministic.
- Objects that hold derived caches serialize only their reflected fields (the
  `FC_REFLECT` member list).

## 3. Versioning

The anchor's `extensions` gets one new member, `state_hash` (`fc::sha256`). A state hash
format that changes later gets a new domain string (`BTS-STATE/v2`) and a new extension
member. The anchor block keeps the one it was produced with.

## 4. Snapshot block and timing

Hashing the full mainnet state takes far longer than one block interval, so the anchor
block cannot carry the hash of its own parent state. Proposal: `state_hash` covers the
state at the end of the last maintenance block before `HARDFORK_PQ1_TIME`.

- Nodes compute it while applying that maintenance block, during the maintenance skip
  slots. Alternatively they compute it in the background from a copy-on-write snapshot,
  which graphene does not have today.
- The anchor block carries the result.
- Nodes that cannot finish in time before they validate the anchor block wait for the
  computation, so they fall behind but do not fork.

# Open questions

1. Completeness of the exclusion and normalization lists (section 1). This needs an audit
   of every evaluator, plugin and node option that writes to spaces 1 and 2.
2. Snapshot timing (section 4): a synchronous computation in the maintenance block, or a
   background computation with a snapshot facility.
3. Whether a Merkle structure (per object type) is worth it. It would let light clients
   prove single objects against the anchor, at the cost of a larger specification.
4. Measurements: the size of the serialized mainnet state and the hashing time on
   reference hardware.

# Reference implementation status

Not implemented. The history anchor reserves `pq_history_anchor::extensions` for
`state_hash`, and consensus rejects a non-empty value until this specification is final.

# Copyright

This document is placed in the public domain.
