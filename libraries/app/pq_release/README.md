# Signed release checkpoints (BSIP PQ-C section 6)

The two files in this folder are compiled into `witness_node`:

- `release_keys.json`: the post-quantum release keys (key commitments, `BTSPQ...`) and the
  number of signatures required (at least 2, with both the lattice and the hash-based family
  among the signers).
- `checkpoints.json`: a JSON array of signed checkpoint sets (`pq_release_checkpoints`), each
  mapping block numbers to v2 block ids (`pq_block_id_v2`, SHA3-256 over the whole block)
  for one chain. Sets for other chains are ignored.

At startup, before any replay, the node verifies every set for its chain against the release
keys and rejects any block at a checkpoint height whose v2 id differs. A set that does not
verify stops the node. Node operators can add keys (`pq-release-key`), raise or change the
threshold (`pq-release-threshold`, at least 2) and load more sets from a file
(`pq-release-checkpoints`), for example on test networks.

Both files are empty until release keys exist. Release process, with `pq_release_tool`:

1. Each release manager creates a key once and publishes its commitment:
   `pq_release_tool keygen ML-DSA-65 my-ml-dsa.seed` or
   `pq_release_tool keygen SLH-DSA-SHA2-128s my-slh-dsa.seed`.
   The commitments go into `release_keys.json` in a reviewed commit.
2. For a release, take the ids of recent irreversible blocks from a trusted node:
   `pq_release_tool block-id block.json` (the output of `get_block`).
3. `pq_release_tool create <chain id> <release> checkpoints.txt set.json`, where
   `checkpoints.txt` holds one `<block number> <v2 id>` pair per line.
4. Every release manager signs: `pq_release_tool sign set.json <scheme> <seed file>`.
5. `pq_release_tool verify set.json` checks the set against the keys compiled into the tool;
   the set is then appended to `checkpoints.json`.
