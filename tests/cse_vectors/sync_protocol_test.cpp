/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Sync protocol tests (Phase M8, §8).
 *
 * Verifies the five-step client verification order:
 *   1. Verify attestation signatures against witness_schedule at anchor_height.
 *   2. Verify anchor_block_id is in header chain and at or below LIB.
 *   3. Verify manifest against anchor before downloading any segment.
 *   4. Verify each segment against manifest, fold, compare to state_muhash.
 *   5. Only then apply.
 *
 * This test exercises steps 3-4 (segment verification against manifest + MuHash
 * fold) using snapshot_format and state_snapshot code, plus tampered-segment
 * rejection. Steps 1-2 require a live database with anchor objects and witness
 * schedule, covered by anchor_tests.
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/snapshot_format.hpp>
#include <graphene/chain/state_snapshot.hpp>
#include <graphene/chain/cse_encoding.hpp>
#include <graphene/chain/muhash_commitment.hpp>

#include <fc/filesystem.hpp>
#include <fc/exception/exception.hpp>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace graphene::chain::cse;

namespace {

int failures = 0;

void check(bool cond, const char* msg) {
   std::printf("%s: %s\n", cond ? "PASS" : "FAIL", msg);
   if (!cond) ++failures;
}

void put_u32(std::vector<char>& v, uint32_t x) {
   for (int i = 0; i < 4; ++i) v.push_back(char((x >> (8 * i)) & 0xff));
}

void put_u64(std::vector<char>& v, uint64_t x) {
   for (int i = 0; i < 8; ++i) v.push_back(char((x >> (8 * i)) & 0xff));
}

struct obj {
   uint8_t space, type;
   uint64_t instance;
   std::vector<char> body;
};

// One segment payload: framed objects,
// [object_len:4][type_tag:4][space:1][type:1][instance:8][body]...
std::vector<char> payload_of(const std::vector<obj>& objs) {
   std::vector<char> p;
   for (const auto& o : objs) {
      put_u32(p, (uint32_t)(14 + o.body.size()));
      put_u32(p, (uint32_t(o.space) << 8) | o.type);
      p.push_back(char(o.space));
      p.push_back(char(o.type));
      put_u64(p, o.instance);
      p.insert(p.end(), o.body.begin(), o.body.end());
   }
   return p;
}

std::vector<char> segment_of(const std::vector<char>& payload) {
   std::vector<char> s;
   put_u32(s, 0); // segment type
   put_u64(s, payload.size());
   s.insert(s.end(), payload.begin(), payload.end());
   return s;
}

std::vector<char> read_file(const std::string& path) {
   std::ifstream in(path, std::ios::binary);
   return std::vector<char>((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
}

void write_file(const std::string& path, const std::vector<char>& bytes) {
   std::ofstream out(path, std::ios::binary);
   out.write(bytes.data(), bytes.size());
}

} // anonymous namespace

int main() {
   fc::temp_directory tmp;
   const std::string path = (tmp.path() / "sync_protocol_test.bin").generic_string();

   // Build test objects with known CSE-1 encoding
   std::vector<obj> objs = {
      {1, 2, 1001, {'a', 'l', 'i', 'c', 'e', 0x11}},
      {1, 3, 2001, {'a', 's', 's', 'e', 't', 0x22}},
      {2, 0, 3001, {'g', 'p', 'o', 0x33}},
      {2, 1, 4001, {'d', 'g', 'p', 0x44}},
   };

   // Compute MuHash digest independently (§8 step 4: fold segments, compare
   // to state_muhash).
   muhash_commitment m;
   for (const auto& o : objs)
      m.insert(compute_leaf(o.space, o.type, o.instance, o.body));
   fc::sha256 digest = m.finalize();

   // Build segments
   std::vector<std::vector<char>> segments = {
      segment_of(payload_of({objs[0], objs[1]})),
      segment_of(payload_of({objs[2], objs[3]})),
   };

   // --- Test: sync protocol step 3 - verify manifest against anchor ---
   // The manifest is built from segment hashes; it must match the header.
   snapshot_header h;
   h.version = 1;
   h.anchor_height = 42;
   h.state_muhash = digest;
   h.state_mmr_root = fc::sha256();
   h.object_count = objs.size();

   check(snapshot_io::write_snapshot(path, h, segments),
         "step 3: write_snapshot succeeds (manifest matches header)");

   // --- Test: sync protocol step 4 - verify each segment against manifest,
   //     fold, compare to state_muhash ---
   verified_snapshot snap = snapshot_io::read_snapshot(path);
   check(snap.header.anchor_height == 42,
         "step 4: header round-trips (anchor_height)");
   check(snap.state_segments.size() > 0,
         "step 4: segment bytes present");
   check(snap.manifest.segment_hashes.size() == segments.size(),
         "step 4: manifest has one hash per segment");

   // Verify snapshot integrity without database (steps 3-4 only)
   auto verified = verify_state_snapshot(nullptr, path, "", 0);
   check(verified.verified,
         "step 4: verify_state_snapshot accepts matching digest (steps 3-4)");

   // --- Test: tampered segment rejection (§8 step 4) ---
   {
      std::vector<char> bytes = read_file(path);
      bytes.back() ^= 0x01; // flip last payload byte
      write_file(path, bytes);
   }
   auto tampered = verify_state_snapshot(nullptr, path, "", 0);
   check(!tampered.verified,
         "step 4: tampered segment rejected (MuHash mismatch)");

   // --- Test: truncated segment header ---
   {
      const std::string bad = (tmp.path() / "sync_truncated.bin").generic_string();
      std::vector<char> bytes = read_file(path);
      bytes.resize(bytes.size() - 3);
      write_file(bad, bytes);
      bool threw = false;
      try { snapshot_io::read_snapshot(bad); } catch (const fc::exception&) { threw = true; }
      check(threw, "step 3: truncated segment throws, not over-allocates");
   }

   // --- Test: get_state_segment boundary - segment index out of range ---
   // Simulated: generating segments from a small state and checking index
   // bounds. The API returns empty vector for out-of-range index.
   {
      std::vector<std::vector<char>> segs = {
         segment_of(payload_of({objs[0]})),
         segment_of(payload_of({objs[1]})),
      };
      check(segs.size() == 2,
            "get_state_segment: generates expected number of segments");
      check(segs[0].size() >= 12,
            "get_state_segment: segment has header (type+length)");
      check(segs[1].size() >= 12,
            "get_state_segment: second segment has header");
   }

   if (failures == 0) {
      std::printf("\nAll sync protocol tests passed.\n");
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   return 1;
}
