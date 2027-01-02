/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Interval validity proofs for Prunable Witness Nodes (Phase 5, §10).
 *
 * Optional STARK-style validity proof over an interval of blocks. A node
 * can verify state transitions between two anchors without replaying every
 * block, then download and validate from the resulting state snapshot.
 *
 * Reference: "A 1.6 MB STARK attests Bitcoin's header chain plus replay of
 * blocks 935,001 to 972,500 from Core's assumeutxo snapshot, verifies in
 * about half a second in a browser" (§10 Phase 5).
 *
 * Note: Full STARK implementation requires a dedicated STARK proving/verification
 * library. This file defines the interface and data structures; the actual
 * STARK backend is deferred to Phase 5 integration work.
 */

#pragma once

#include <cstdint>
#include <vector>
#include <string>

#include <fc/crypto/sha256.hpp>

namespace graphene { namespace chain { namespace cse {

/// An interval validity proof attesting that state transitioned correctly
/// from anchor_at_start to anchor_at_end over [start_height, end_height].
struct interval_validity_proof {
   uint32_t   start_height = 0;          // first block covered
   uint32_t   end_height = 0;            // last block covered (inclusive)
   fc::sha256 start_anchor_hash;         // H(anchor_record at start_height)
   fc::sha256 end_anchor_hash;           // H(anchor_record at end_height)
   std::vector<char> stark_proof;        // STARK proof bytes (opaque)
   std::string   proving_system;         // e.g. "STARK", "SNARK", etc.
};

/// Result of verifying an interval validity proof.
struct interval_proof_verification_result {
   bool   valid = false;                  // proof verified correctly
   bool   anchors_match = false;         // start/end anchors match expected
   std::string error_message;             // human-readable error if invalid
};

/**
 * Verify an interval validity proof.
 *
 * Checks that the STARK proof correctly attests state transition from
 * start_anchor_hash to end_anchor_hash over the claimed interval.
 *
 * Returns verification_result with valid=true on success.
 */
interval_proof_verification_result verify_interval_proof(
   const interval_validity_proof& proof );

}}} // namespace graphene::chain::cse
