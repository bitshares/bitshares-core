/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * State MMR tests (Phase 4, §4.2).
 *
 * Verifies:
 *  * root matches an independently computed MMR (perfect-tree peaks, bagged)
 *  * inclusion proofs verify for every leaf and reject tampered inputs
 *  * exclusion proofs bracket absent targets and reject present ones
 *  * serialize/deserialize round-trips the root
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/state_mmr.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace graphene::chain::cse;

namespace {

int failures = 0;

void check(bool cond, const std::string& msg) {
   if (cond) {
      std::printf("PASS: %s\n", msg.c_str());
   } else {
      std::printf("FAIL: %s\n", msg.c_str());
      ++failures;
   }
}

fc::sha256 pair_hash(const fc::sha256& a, const fc::sha256& b) {
   fc::sha256::encoder enc;
   enc.write(a.data(), a.data_size());
   enc.write(b.data(), b.data_size());
   return enc.result();
}

/// Independent reference: perfect tree over the given level.
fc::sha256 perfect_root(std::vector<fc::sha256> level) {
   while (level.size() > 1) {
      std::vector<fc::sha256> next;
      for (size_t k = 0; k + 1 < level.size(); k += 2)
         next.push_back(pair_hash(level[k], level[k + 1]));
      level = std::move(next);
   }
   return level[0];
}

/// Independent reference: peaks from the binary decomposition of n, bagged.
fc::sha256 ref_root(const std::vector<fc::sha256>& leaves) {
   std::vector<fc::sha256> peaks;
   size_t i = 0;
   size_t n = leaves.size();
   for (int bit = 63; bit >= 0; --bit) {
      if ((n >> bit) & 1) {
         size_t sz = size_t(1) << bit;
         std::vector<fc::sha256> chunk(leaves.begin() + i, leaves.begin() + i + sz);
         peaks.push_back(perfect_root(std::move(chunk)));
         i += sz;
      }
   }
   if (peaks.empty()) return fc::sha256();
   fc::sha256 r = peaks[0];
   for (size_t k = 1; k < peaks.size(); ++k) r = pair_hash(r, peaks[k]);
   return r;
}

mmr_leaf make_leaf(uint64_t i) {
   mmr_leaf leaf;
   leaf.space = 1;
   leaf.type = 2;
   leaf.instance = i;
   leaf.hash = fc::sha256::hash("leaf" + std::to_string(i));
   return leaf;
}

} // anonymous namespace

int main() {
   // --- root matches the reference for a range of leaf counts ---
   {
      bool ok = true;
      std::vector<fc::sha256> hashes;
      state_mmr mmr;
      for (uint64_t n = 0; n <= 16; ++n) {
         if (n > 0) {
            mmr_leaf leaf = make_leaf(n);
            hashes.push_back(leaf.hash);
            mmr.push_leaf(leaf);
         }
         if (mmr.root() != ref_root(hashes)) {
            std::printf("  root mismatch at n=%llu\n", (unsigned long long)n);
            ok = false;
         }
      }
      check(ok, "root matches independent MMR for n = 0..16");
   }

   // --- inclusion proofs for every leaf, n = 1..16 ---
   {
      bool ok = true;
      for (uint64_t n = 1; n <= 16 && ok; ++n) {
         state_mmr mmr;
         std::vector<mmr_leaf> leaves;
         for (uint64_t i = 0; i < n; ++i) {
            leaves.push_back(make_leaf(i));
            mmr.push_leaf(leaves.back());
         }
         fc::sha256 root = mmr.root();
         for (uint64_t i = 0; i < n; ++i) {
            auto proof = mmr.inclusion_proof(i);
            if (!mmr.verify_inclusion(proof, leaves[i].hash, root)) {
               std::printf("  inclusion failed n=%llu i=%llu\n",
                           (unsigned long long)n, (unsigned long long)i);
               ok = false;
               break;
            }
            // Tampered leaf hash must fail.
            if (mmr.verify_inclusion(proof, fc::sha256::hash(std::string("bad")), root)) {
               std::printf("  tampered leaf accepted n=%llu i=%llu\n",
                           (unsigned long long)n, (unsigned long long)i);
               ok = false;
               break;
            }
            // Tampered root must fail.
            if (mmr.verify_inclusion(proof, leaves[i].hash, fc::sha256::hash(std::string("bad")))) {
               std::printf("  tampered root accepted n=%llu i=%llu\n",
                           (unsigned long long)n, (unsigned long long)i);
               ok = false;
               break;
            }
         }
      }
      check(ok, "inclusion proofs verify and reject tampering, n = 1..16");
   }

   // --- exclusion proofs ---
   {
      state_mmr mmr;
      std::vector<mmr_leaf> leaves;
      for (uint64_t i = 0; i < 8; ++i) {
         leaves.push_back(make_leaf(i * 2)); // even instances only
         mmr.push_leaf(leaves.back());
      }
      fc::sha256 root = mmr.root();

      auto absent = mmr.exclusion_proof(1, 2, 5); // between 4 and 6
      check(absent.has_before && absent.has_after &&
            mmr.verify_exclusion(absent, root),
            "exclusion proof verifies for absent target");

      auto first = mmr.exclusion_proof(1, 1, 5); // type 1 sorts before all leaves
      check(!first.has_before && first.has_after && mmr.verify_exclusion(first, root),
            "exclusion proof at low boundary");

      auto last = mmr.exclusion_proof(1, 2, 99); // after all leaves
      check(last.has_before && !last.has_after && mmr.verify_exclusion(last, root),
            "exclusion proof at high boundary");

      auto present = mmr.exclusion_proof(1, 2, 4); // existing leaf
      check(!mmr.verify_exclusion(present, root),
            "exclusion proof rejects a present target");

      // Tampered target between neighbours must fail.
      auto shifted = absent;
      shifted.target_instance = 3; // 3 is between 2 and 4 -> still valid bracket?
      // 3 is absent too, so its own bracket is valid; instead shift to 6 (present).
      shifted.target_instance = 6;
      check(!mmr.verify_exclusion(shifted, root),
            "exclusion proof rejects a target equal to a neighbour");
   }

   // --- serialization round-trip ---
   {
      state_mmr mmr;
      for (uint64_t i = 0; i < 13; ++i) mmr.push_leaf(make_leaf(i));
      auto data = mmr.serialize();
      state_mmr restored = state_mmr::deserialize(data);
      check(restored.leaf_count() == mmr.leaf_count() &&
            restored.root() == mmr.root(),
            "serialize/deserialize preserves leaves and root");
   }

   // --- MMR root is deterministic regardless of insertion order ---
   // This simulates compute_state_mmr_root(): collect leaves from all
   // include-set types, sort by (space, type, instance), then push to MMR.
   // The root must match an independent reference regardless of the order
   // in which leaves were collected.
   {
      // Build leaves in unsorted order (mixed spaces/types/instances)
      std::vector<mmr_leaf> unsorted;
      unsorted.push_back({1, 22, 5, fc::sha256::hash(std::string("a"))});
      unsorted.push_back({2, 0, 1, fc::sha256::hash(std::string("b"))});
      unsorted.push_back({1, 2, 3, fc::sha256::hash(std::string("c"))});
      unsorted.push_back({2, 18, 2, fc::sha256::hash(std::string("d"))});
      unsorted.push_back({1, 15, 7, fc::sha256::hash(std::string("e"))});
      unsorted.push_back({2, 6, 9, fc::sha256::hash(std::string("f"))});

      // Reference: sort then push
      std::vector<mmr_leaf> sorted = unsorted;
      std::sort(sorted.begin(), sorted.end());
      state_mmr ref_mmr;
      for (const auto& leaf : sorted) ref_mmr.push_leaf(leaf);
      fc::sha256 ref_root = ref_mmr.root();

      // Unsorted insertion gives a different root (sorting is essential)
      state_mmr unsorted_mmr;
      for (const auto& leaf : unsorted) unsorted_mmr.push_leaf(leaf);
      check(unsorted_mmr.root() != ref_root,
            "unsorted insertion gives different root (sorting required)");

      // Sorted insertion gives deterministic root matching the reference
      state_mmr sorted_mmr;
      for (const auto& leaf : sorted) sorted_mmr.push_leaf(leaf);
      check(sorted_mmr.root() == ref_root,
            "sorted insertion gives deterministic root");

      // Reverse insertion also gives a different root (order matters)
      std::vector<mmr_leaf> reversed = unsorted;
      std::reverse(reversed.begin(), reversed.end());
      state_mmr reversed_mmr;
      for (const auto& leaf : reversed) reversed_mmr.push_leaf(leaf);
      check(reversed_mmr.root() != ref_root,
            "reverse insertion gives different root (order matters)");
   }

   if (failures == 0) {
      std::printf("\nAll state MMR tests passed.\n");
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   return 1;
}
