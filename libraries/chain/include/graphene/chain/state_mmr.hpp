/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Merkle Mountain Range (MMR) implementation for Phase 4.
 *
 * MMR over canonical leaves sorted by (space, type, instance).
 * Provides inclusion and adjacent-neighbour exclusion proofs.
 * Published alongside MuHash digest at annual pins only (§4.2).
 *
 * Structure: an append-only forest of perfect binary trees. With n leaves,
 * the tree sizes are the set bits of n (largest first), so n = 7 gives trees
 * of 4, 2 and 1 leaves. The root folds the peak hashes left to right:
 *   root = H( H( H(p0, p1), p2 ), ... )
 */

#pragma once

#include <cstdint>
#include <vector>
#include <string>
#include <algorithm>

#include <fc/crypto/sha256.hpp>

namespace graphene { namespace chain { namespace cse {

/// MMR leaf: hash of (space, type, instance, canonical_body)
struct mmr_leaf {
   uint8_t   space = 0;
   uint8_t   type = 0;
   uint64_t  instance = 0;
   fc::sha256 hash;  // leaf hash = SHA256(space || type || instance || canonical_body)

   bool operator<(const mmr_leaf& other) const {
      if (space != other.space) return space < other.space;
      if (type != other.type) return type < other.type;
      return instance < other.instance;
   }
};

/// MMR proof for inclusion.
///
/// Self-contained: the verifier needs only the proven leaf hash, this proof,
/// and the root. `leaf_count` fixes the peak layout; `siblings` is the path
/// from the leaf up to its peak root; `other_peaks` are the remaining peak
/// hashes in left-to-right order.
struct mmr_inclusion_proof {
   uint64_t leaf_index = 0;             // index of the proven leaf
   uint64_t leaf_count = 0;             // total leaves in the MMR at proof time
   std::vector<fc::sha256> siblings;    // sibling hashes, bottom-up
   std::vector<fc::sha256> other_peaks; // peaks other than the leaf's, left-to-right
};

/// MMR proof for exclusion (adjacent-neighbour).
///
/// Proves that the target (space, type, instance) is absent by proving the
/// presence of its immediate neighbours. The target is carried so the
/// verifier can check the bracketing itself.
struct mmr_exclusion_proof {
   uint8_t  target_space = 0;
   uint8_t  target_type = 0;
   uint64_t target_instance = 0;
   bool has_before = false;
   bool has_after = false;
   mmr_leaf before_leaf;                // leaf immediately before target
   mmr_leaf after_leaf;                 // leaf immediately after target
   mmr_inclusion_proof before_proof;    // proof for before_leaf
   mmr_inclusion_proof after_proof;     // proof for after_leaf
};

/// Merkle Mountain Range over canonical state leaves
///
/// Append-only: leaves are added in sorted (space, type, instance) order.
/// Supports inclusion and adjacent-neighbour exclusion proofs.
class state_mmr {
public:
   state_mmr() = default;

   /// Add a leaf to the MMR. Returns the leaf index.
   uint64_t push_leaf(const mmr_leaf& leaf);

   /// Compute the MMR root hash.
   fc::sha256 root() const;

   /// Number of leaves in the MMR.
   uint64_t leaf_count() const { return _leaves.size(); }

   /// Generate an inclusion proof for leaf at index.
   mmr_inclusion_proof inclusion_proof(uint64_t leaf_index) const;

   /// Generate an exclusion proof for a missing leaf.
   /// Returns proofs for the adjacent neighbours.
   mmr_exclusion_proof exclusion_proof(uint8_t space, uint8_t type, uint64_t instance) const;

   /// Verify an inclusion proof against the root.
   bool verify_inclusion(const mmr_inclusion_proof& proof,
                         const fc::sha256& leaf_hash,
                         const fc::sha256& root) const;

   /// Verify an exclusion proof against the root.
   bool verify_exclusion(const mmr_exclusion_proof& proof,
                         const fc::sha256& root) const;

   /// Get all leaves (for debugging/serialization)
   const std::vector<mmr_leaf>& leaves() const { return _leaves; }

   /// Peak sizes for a leaf count: the set bits of n, largest first.
   static std::vector<uint64_t> peak_sizes(uint64_t leaf_count);

   /// Serialize MMR for snapshot
   std::vector<char> serialize() const;

   /// Deserialize MMR from snapshot
   static state_mmr deserialize(const std::vector<char>& data);

private:
   std::vector<mmr_leaf> _leaves;
   std::vector<fc::sha256> _nodes;        // node hashes in creation (post) order
   std::vector<uint32_t> _peak_indices;   // node index of each peak, left-to-right
   std::vector<uint32_t> _peak_heights;   // height of each peak, decreasing left-to-right

   static fc::sha256 hash_pair(const fc::sha256& a, const fc::sha256& b);
};

}}} // namespace graphene::chain::cse
