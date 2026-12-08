# Post-quantum BSIP drafts

These are the **Phase 0 BSIP drafts** for the BitShares post-quantum migration. They are
derived from `../POST_QUANTUM_MIGRATION.md` (revision 7), which stays the overall design
document. The drafts split it into pieces that can be reviewed, voted on and audited one by
one, as the plan's §9.1 requires.

| Draft | Title | Type | Hardfork |
|---|---|---|---|
| [PQ-0](bsip-pq-0.md) | Post-quantum migration: threat model, principles and roadmap | Informational | — |
| [PQ-A](bsip-pq-a.md) | Post-quantum keys, signatures, v2 transactions and blocks | Protocol | HF-PQ1 |
| [PQ-B](bsip-pq-b.md) | Crypto-agility: disabled schemes, hard limits, fee caps, canaries | Protocol | HF-PQ1 |
| [PQ-C](bsip-pq-c.md) | Authority-change delays and history anchor | Protocol | HF-PQ1 |
| [PQ-C-1](bsip-pq-c-state-hash.md) | Canonical state hash for the history anchor (companion to PQ-C) | Protocol | HF-PQ1 |
| [PQ-D](bsip-pq-d.md) | Account security: recovery, contest, guardians, sentinels, vault, light profile | Protocol | HF-PQ1b |
| [PQ-E](bsip-pq-e.md) | Memo v2 with a hybrid KEM, HTLC v2, and an on-chain key registry | Protocol | HF-PQ1b |
| [PQ-F](bsip-pq-f.md) | Requiring post-quantum authorities and the ECDSA sunset | Protocol | HF-PQ2 / HF-PQ3 |

Status of all drafts: **Draft, not yet submitted.** BSIP numbers are assigned by the BSIP
editors when the drafts are submitted to the `bitshares/bsips` repository. Until then they
are referred to as PQ-0 … PQ-F.

Conventions used in all drafts:
- "MUST", "MUST NOT", "SHOULD" and "MAY" follow RFC 2119.
- `‖` denotes byte concatenation.
- Section references of the form "plan §x" point to `POST_QUANTUM_MIGRATION.md`.
- The former open constants are decided (plan §13 lists each decision and its reason). The
  values below are those of the reference implementation; committee parameters among them
  can still be changed by the committee within the stated limits.

Reference implementation: the cryptographic layer (`fc::pq`) lives in bitshares-fc on the
branch `post-quantum-migration-plan`; see its `POST_QUANTUM.md`. The
non-consensus wallet / API support of Phase 2 lives in this repository
(`libraries/wallet/wallet_pq.cpp`, `crypto_api`). The consensus parts are implemented in this
repository behind placeholder hardfork times (`HARDFORK_PQ1_TIME`, `HARDFORK_PQ2_TIME`,
`HARDFORK_PQ3_TIME`). Each draft's "Reference implementation status" section says what is
implemented and what is not.
