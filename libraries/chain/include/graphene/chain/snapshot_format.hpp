/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Snapshot file format for Phase 2 state-snapshot boot.
 *
 * File format:
 *   Header: 4 bytes magic "BTS1", 4 bytes version, 8 bytes anchor_height,
 *           32 bytes anchor_block_id, 32 bytes state_muhash,
 *           32 bytes state_mmr_root, 8 bytes object_count,
 *           32 bytes prev_anchor_hash
 *   Segments: [count: 8 bytes] followed by segment data
 *             Each segment: 4 bytes type (LE), 8 bytes length (LE), payload
 *
 * The same segment layout is used in memory: the flat `state_segments`
 * buffer is a concatenation of type(4 LE) + length(8 LE) + payload.
 *
 * A segment payload is a sequence of framed CSE-1 objects:
 *   object_len(4 LE) + type_tag(4 LE) + space(1) + type(1) + instance(8 LE)
 *   + canonical_body(object_len - 14)
 * The length prefix makes object boundaries unambiguous.
 */

#pragma once

#include <cstdint>
#include <vector>
#include <string>
#include <memory>

#include <fc/crypto/sha256.hpp>
#include <fc/crypto/ripemd160.hpp>

namespace graphene { namespace chain { namespace cse {

/// Snapshot file header
struct snapshot_header {
   char magic[4] = {'B','T','S','1'}; // "BTS1"
   uint32_t version = 1;
   uint64_t anchor_height = 0;
   fc::ripemd160 anchor_block_id;
   fc::sha256 state_muhash;
   fc::sha256 state_mmr_root;
   uint64_t object_count = 0;
   fc::sha256 prev_anchor_hash;
   
   bool is_valid() const {
      return magic[0] == 'B' && magic[1] == 'T' && magic[2] == 'S' && magic[3] == '1';
   }
};

/// Segment header
struct segment_header {
   uint32_t type = 0;          // segment type (object space/type)
   uint64_t length = 0;        // data length in bytes
};

/// Snapshot manifest
struct snapshot_manifest {
   fc::sha256 anchor_hash;
   fc::sha256 state_muhash;
   fc::sha256 state_mmr_root;
   uint64_t object_count = 0;
   std::vector<fc::sha256> segment_hashes;
};

/// Verified snapshot result
struct verified_snapshot {
   snapshot_header header;              // carries anchor_height
   std::vector<char> state_segments;
   snapshot_manifest manifest;
   bool verified = false;
};

/// Snapshot reader/writer
class snapshot_io {
public:
   /// Write snapshot to file. Each segment is the canonical
   /// type(4 LE) + length(8 LE) + payload form; the length must match.
   static bool write_snapshot(const std::string& path,
                               const snapshot_header& header,
                               const std::vector<std::vector<char>>& segments);
   
   /// Read and verify snapshot
   static verified_snapshot read_snapshot(const std::string& path);
   
   /// Verify snapshot integrity (all 5 steps)
   static bool verify_snapshot(const verified_snapshot& snap,
                                const fc::sha256& expected_muhash,
                                const fc::sha256& expected_mmr_root);

private:
   static bool write_header(std::ostream& out, const snapshot_header& h);
   static bool read_header(std::istream& in, snapshot_header& h);
   static bool write_segment(std::ostream& out, uint32_t type, const std::vector<char>& data);
   static bool read_segment(std::istream& in, uint32_t& type, std::vector<char>& data);
   static fc::sha256 compute_segment_hash(const std::vector<char>& data);
};

}} } // namespace graphene::chain::cse

FC_REFLECT( graphene::chain::cse::snapshot_manifest,
            (anchor_hash)(state_muhash)(state_mmr_root)(object_count)(segment_hashes) )
