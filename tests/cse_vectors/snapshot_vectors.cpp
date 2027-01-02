/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Snapshot format tests (Phase 2, §8).
 *
 * Verifies:
 *  * write -> read round-trips the header and the canonical segment bytes
 *  * verify_state_snapshot accepts segments that fold to the header digest
 *  * a tampered segment is rejected
 *  * a truncated file throws instead of over-allocating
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
      put_u32(p, (uint32_t(o.space) << 8) | o.type); // arbitrary pinned tag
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
   const std::string path = (tmp.path() / "snapshot_test.bin").generic_string();

   std::vector<obj> objs = {
      {1, 2, 1001, {'a', 'l', 'i', 'c', 'e', 0x11}},
      {1, 3, 2001, {'a', 's', 's', 'e', 't', 0x22}},
   };

   // Digest of the same objects, computed independently.
   muhash_commitment m;
   for (const auto& o : objs)
      m.insert(compute_leaf(o.space, o.type, o.instance, o.body));
   fc::sha256 digest = m.finalize();

   std::vector<std::vector<char>> segments = {
      segment_of(payload_of({objs[0]})),
      segment_of(payload_of({objs[1]})),
   };

   snapshot_header h;
   h.version = 1;
   h.anchor_height = 42;
   h.state_muhash = digest;
   h.state_mmr_root = fc::sha256();
   h.object_count = objs.size();

   check(snapshot_io::write_snapshot(path, h, segments), "write_snapshot succeeds");

   verified_snapshot snap = snapshot_io::read_snapshot(path);
   check(snap.header.anchor_height == 42, "header round-trips");

   std::vector<char> all_segments;
   for (const auto& s : segments)
      all_segments.insert(all_segments.end(), s.begin(), s.end());
   check(snap.state_segments == all_segments,
         "segment bytes round-trip in canonical form");
   check(snap.manifest.segment_hashes.size() == segments.size(),
         "manifest has one hash per segment");

   auto verified = verify_state_snapshot(nullptr, path, "", 0);
   check(verified.verified, "verify_state_snapshot accepts a matching digest");

   // Tamper with one payload byte; the folded MuHash no longer matches.
   {
      std::vector<char> bytes = read_file(path);
      bytes.back() ^= 0x01;
      write_file(path, bytes);
   }
   auto tampered = verify_state_snapshot(nullptr, path, "", 0);
   check(!tampered.verified, "verify_state_snapshot rejects a tampered segment");

   // Truncated segment header must throw, not over-allocate.
   {
      const std::string bad = (tmp.path() / "snapshot_truncated.bin").generic_string();
      std::vector<char> bytes = read_file(path);
      bytes.resize(bytes.size() - 3);
      write_file(bad, bytes);
      bool threw = false;
      try { snapshot_io::read_snapshot(bad); } catch (const fc::exception&) { threw = true; }
      check(threw, "truncated snapshot throws");
   }

   if (failures == 0) {
      std::printf("\nAll snapshot tests passed.\n");
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   return 1;
}
