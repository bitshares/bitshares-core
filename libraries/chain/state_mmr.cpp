/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Merkle Mountain Range (MMR) implementation (Phase 4, §4.2).
 *
 * MMR over canonical leaves sorted by (space, type, instance).
 * Provides inclusion and adjacent-neighbour exclusion proofs.
 * Published alongside MuHash digest at annual pins only (§4.2).
 */

#include <graphene/chain/state_mmr.hpp>

#include <cstring>
#include <stdexcept>

namespace graphene { namespace chain { namespace cse {

fc::sha256 state_mmr::hash_pair(const fc::sha256& a, const fc::sha256& b) {
   fc::sha256::encoder enc;
   enc.write(a.data(), a.data_size());
   enc.write(b.data(), b.data_size());
   return enc.result();
}

std::vector<uint64_t> state_mmr::peak_sizes(uint64_t leaf_count) {
   // A forest of perfect binary trees whose sizes are the set bits of the
   // leaf count, largest first. n = 7 gives {4, 2, 1}. n = 0 gives {}.
   std::vector<uint64_t> sizes;
   for (int bit = 63; bit >= 0; --bit) {
      if ((leaf_count >> bit) & 1)
         sizes.push_back(uint64_t(1) << bit);
   }
   return sizes;
}

uint64_t state_mmr::push_leaf(const mmr_leaf& leaf) {
   uint64_t index = _leaves.size();
   _leaves.push_back(leaf);

   // Append the leaf node.
   _nodes.push_back(leaf.hash);
   uint32_t pos = static_cast<uint32_t>(_nodes.size() - 1);
   uint32_t height = 0;

   // Merge with the previous peak while both have the same height.
   // Peak heights decrease left to right, so at most one merge per height.
   while (!_peak_heights.empty() && _peak_heights.back() == height) {
      uint32_t prev = _peak_indices.back();
      _peak_indices.pop_back();
      _peak_heights.pop_back();

      _nodes.push_back(hash_pair(_nodes[prev], _nodes[pos]));
      pos = static_cast<uint32_t>(_nodes.size() - 1);
      ++height;
   }

   _peak_indices.push_back(pos);
   _peak_heights.push_back(height);
   return index;
}

fc::sha256 state_mmr::root() const {
   if (_peak_indices.empty()) return fc::sha256();
   // Bag the peaks left to right: r = H(H(H(p0, p1), p2), ...).
   fc::sha256 r = _nodes[_peak_indices[0]];
   for (size_t i = 1; i < _peak_indices.size(); ++i) {
      r = hash_pair(r, _nodes[_peak_indices[i]]);
   }
   return r;
}

mmr_inclusion_proof state_mmr::inclusion_proof(uint64_t leaf_index) const {
   mmr_inclusion_proof proof;
   proof.leaf_index = leaf_index;
   proof.leaf_count = _leaves.size();
   if (leaf_index >= _leaves.size()) {
      return proof; // empty proof for invalid index
   }

   // Locate the peak that contains the leaf.
   auto sizes = peak_sizes(_leaves.size());
   uint64_t start = 0;
   size_t peak_pos = 0;
   for (; peak_pos < sizes.size(); ++peak_pos) {
      if (leaf_index < start + sizes[peak_pos]) break;
      start += sizes[peak_pos];
   }

   // Rebuild the levels of that peak from its leaves, recording the sibling
   // of the path node at each level.
   std::vector<fc::sha256> level;
   level.reserve(static_cast<size_t>(sizes[peak_pos]));
   for (uint64_t i = start; i < start + sizes[peak_pos]; ++i)
      level.push_back(_leaves[i].hash);

   uint64_t pos = leaf_index - start;
   while (level.size() > 1) {
      proof.siblings.push_back(level[pos ^ 1]);
      std::vector<fc::sha256> next;
      next.reserve(level.size() / 2);
      for (size_t k = 0; k + 1 < level.size(); k += 2)
         next.push_back(hash_pair(level[k], level[k + 1]));
      level = std::move(next);
      pos >>= 1;
   }

   // All other peaks, left to right.
   for (size_t k = 0; k < _peak_indices.size(); ++k) {
      if (k != peak_pos)
         proof.other_peaks.push_back(_nodes[_peak_indices[k]]);
   }

   return proof;
}

mmr_exclusion_proof state_mmr::exclusion_proof(uint8_t space, uint8_t type, uint64_t instance) const {
   mmr_exclusion_proof proof;
   proof.target_space = space;
   proof.target_type = type;
   proof.target_instance = instance;

   // Find the position where this leaf would be inserted.
   mmr_leaf target;
   target.space = space;
   target.type = type;
   target.instance = instance;

   auto it = std::lower_bound(_leaves.begin(), _leaves.end(), target);

   if (it != _leaves.begin()) {
      proof.has_before = true;
      proof.before_leaf = *(it - 1);
      proof.before_proof = inclusion_proof((it - 1) - _leaves.begin());
   }

   if (it != _leaves.end()) {
      proof.has_after = true;
      proof.after_leaf = *it;
      proof.after_proof = inclusion_proof(it - _leaves.begin());
   }

   return proof;
}

bool state_mmr::verify_inclusion(const mmr_inclusion_proof& proof,
                                 const fc::sha256& leaf_hash,
                                 const fc::sha256& root) const {
   if (proof.leaf_count == 0 || proof.leaf_index >= proof.leaf_count)
      return false;

   // Recompute the peak layout from the claimed leaf count.
   auto sizes = peak_sizes(proof.leaf_count);
   uint64_t start = 0;
   size_t peak_pos = 0;
   for (; peak_pos < sizes.size(); ++peak_pos) {
      if (proof.leaf_index < start + sizes[peak_pos]) break;
      start += sizes[peak_pos];
   }
   if (peak_pos >= sizes.size()) return false;

   // Path length must equal the height of the peak's perfect tree.
   size_t height = 0;
   for (uint64_t s = sizes[peak_pos]; s > 1; s >>= 1) ++height;
   if (proof.siblings.size() != height) return false;
   if (proof.other_peaks.size() + 1 != sizes.size()) return false;

   // Fold the leaf up to its peak root.
   uint64_t pos = proof.leaf_index - start;
   fc::sha256 h = leaf_hash;
   for (const auto& sibling : proof.siblings) {
      h = (pos & 1) ? hash_pair(sibling, h) : hash_pair(h, sibling);
      pos >>= 1;
   }

   // Reassemble the peaks and bag them left to right.
   std::vector<fc::sha256> peaks;
   peaks.reserve(sizes.size());
   size_t other = 0;
   for (size_t k = 0; k < sizes.size(); ++k) {
      peaks.push_back(k == peak_pos ? h : proof.other_peaks[other++]);
   }
   fc::sha256 r = peaks[0];
   for (size_t k = 1; k < peaks.size(); ++k)
      r = hash_pair(r, peaks[k]);

   return r == root;
}

bool state_mmr::verify_exclusion(const mmr_exclusion_proof& proof,
                                 const fc::sha256& root) const {
   if (!proof.has_before && !proof.has_after) return false;

   mmr_leaf target;
   target.space = proof.target_space;
   target.type = proof.target_type;
   target.instance = proof.target_instance;

   if (proof.has_before) {
      if (!(proof.before_leaf < target)) return false;
      if (!verify_inclusion(proof.before_proof, proof.before_leaf.hash, root)) return false;
   }
   if (proof.has_after) {
      if (!(target < proof.after_leaf)) return false;
      if (!verify_inclusion(proof.after_proof, proof.after_leaf.hash, root)) return false;
   }
   return true;
}

std::vector<char> state_mmr::serialize() const {
   std::vector<char> data;
   data.reserve(8 + _leaves.size() * (10 + 32));

   // Write leaf count
   uint64_t count = _leaves.size();
   for (int i = 0; i < 8; ++i) {
      data.push_back((count >> (8 * i)) & 0xFF);
   }

   // Write leaves
   for (const auto& leaf : _leaves) {
      data.push_back(leaf.space);
      data.push_back(leaf.type);
      uint64_t inst = leaf.instance;
      for (int i = 0; i < 8; ++i) {
         data.push_back((inst >> (8 * i)) & 0xFF);
      }
      data.insert(data.end(), leaf.hash.data(), leaf.hash.data() + 32);
   }

   return data;
}

state_mmr state_mmr::deserialize(const std::vector<char>& data) {
   state_mmr mmr;

   if (data.size() < 8) return mmr;

   // Read leaf count
   uint64_t count = 0;
   for (int i = 0; i < 8; ++i) {
      count |= (uint64_t)(data[i] & 0xFF) << (8 * i);
   }

   size_t pos = 8;
   for (uint64_t i = 0; i < count && pos + 10 + 32 <= data.size(); ++i) {
      mmr_leaf leaf;
      leaf.space = data[pos++];
      leaf.type = data[pos++];
      uint64_t inst = 0;
      for (int j = 0; j < 8; ++j) {
         inst |= (uint64_t)(data[pos++] & 0xFF) << (8 * j);
      }
      leaf.instance = inst;

      std::memcpy(&leaf.hash, data.data() + pos, 32);
      pos += 32;

      mmr.push_leaf(leaf);
   }

   return mmr;
}

}}} // namespace graphene::chain::cse
