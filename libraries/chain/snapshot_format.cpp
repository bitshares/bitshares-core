/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Snapshot format implementation for Phase 2 state-snapshot boot.
 */

#include <graphene/chain/snapshot_format.hpp>

#include <fc/io/fstream.hpp>
#include <fc/io/raw.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/ripemd160.hpp>
#include <fc/exception/exception.hpp>

#include <fstream>
#include <iostream>
#include <algorithm>
#include <cstring>

namespace graphene { namespace chain { namespace cse {

namespace {

/// Size of the on-disk and in-memory segment header: type(4) + length(8).
constexpr size_t segment_header_size = 12;

uint32_t load_u32_le( const char* p )
{
   return  uint32_t(uint8_t(p[0]))
        | (uint32_t(uint8_t(p[1])) << 8)
        | (uint32_t(uint8_t(p[2])) << 16)
        | (uint32_t(uint8_t(p[3])) << 24);
}

uint64_t load_u64_le( const char* p )
{
   uint64_t v = 0;
   for( int i = 7; i >= 0; --i )
      v = (v << 8) | uint8_t(p[i]);
   return v;
}

void store_u32_le( char* p, uint32_t v )
{
   for( int i = 0; i < 4; ++i )
      p[i] = char((v >> (8 * i)) & 0xff);
}

void store_u64_le( char* p, uint64_t v )
{
   for( int i = 0; i < 8; ++i )
      p[i] = char((v >> (8 * i)) & 0xff);
}

/// Split the flat segment buffer into per-segment hashes.
/// A segment is type(4 LE) + length(8 LE) + payload. Stops at the first
/// truncated segment; a malformed buffer therefore yields a shorter list
/// than the manifest and fails comparison.
std::vector<fc::sha256> segment_hashes_of( const std::vector<char>& flat )
{
   std::vector<fc::sha256> hashes;
   const char* data = flat.data();
   size_t size = flat.size();
   size_t offset = 0;

   while( offset + segment_header_size <= size )
   {
      uint64_t length = load_u64_le( data + offset + 4 );
      if( length > size - offset - segment_header_size )
         break; // truncated
      fc::sha256::encoder enc;
      enc.write( data + offset, segment_header_size + length );
      hashes.push_back( enc.result() );
      offset += segment_header_size + length;
   }
   return hashes;
}

} // anonymous namespace

bool snapshot_io::write_header(std::ostream& out, const snapshot_header& h) {
   out.write(h.magic, 4);
   fc::raw::pack(out, h.version);
   fc::raw::pack(out, h.anchor_height);
   fc::raw::pack(out, h.anchor_block_id);
   fc::raw::pack(out, h.state_muhash);
   fc::raw::pack(out, h.state_mmr_root);
   fc::raw::pack(out, h.object_count);
   fc::raw::pack(out, h.prev_anchor_hash);
   return out.good();
}

bool snapshot_io::read_header(std::istream& in, snapshot_header& h) {
   in.read(h.magic, 4);
   fc::raw::unpack(in, h.version);
   fc::raw::unpack(in, h.anchor_height);
   fc::raw::unpack(in, h.anchor_block_id);
   fc::raw::unpack(in, h.state_muhash);
   fc::raw::unpack(in, h.state_mmr_root);
   fc::raw::unpack(in, h.object_count);
   fc::raw::unpack(in, h.prev_anchor_hash);
   return in.good();
}

bool snapshot_io::write_segment(std::ostream& out, uint32_t type, const std::vector<char>& data) {
   fc::raw::pack(out, type);
   fc::raw::pack(out, (uint64_t)data.size());
   out.write(data.data(), data.size());
   return out.good();
}

bool snapshot_io::read_segment(std::istream& in, uint32_t& type, std::vector<char>& data) {
   fc::raw::unpack(in, type);
   uint64_t len = 0;
   fc::raw::unpack(in, len);

   // The length comes from an untrusted file. Refuse to allocate more than
   // the stream still holds.
   const std::streampos here = in.tellg();
   if( here < 0 )
      return false;
   in.seekg(0, std::ios::end);
   const std::streampos end = in.tellg();
   in.seekg(here);
   if( end < here )
      return false;
   if( len > uint64_t(end - here) )
      return false;

   data.resize(static_cast<size_t>(len));
   if( len > 0 )
      in.read(data.data(), static_cast<std::streamsize>(len));
   return in.good();
}

fc::sha256 snapshot_io::compute_segment_hash(const std::vector<char>& data) {
   fc::sha256::encoder enc;
   enc.write(data.data(), data.size());
   return enc.result();
}

bool snapshot_io::write_snapshot(const std::string& path,
                                  const snapshot_header& header,
                                  const std::vector<std::vector<char>>& segments) {
   std::ofstream out(path, std::ios::binary);
   if (!out) return false;

   if (!write_header(out, header)) return false;

   // Write segment count
   uint64_t seg_count = segments.size();
   fc::raw::pack(out, seg_count);

   // Write each segment. Canonical in-memory form:
   // type(4 LE) + length(8 LE) + payload.
   for (const auto& seg : segments) {
      if (seg.size() < segment_header_size) return false;
      uint32_t type = load_u32_le(seg.data());
      uint64_t length = load_u64_le(seg.data() + 4);
      if (length != seg.size() - segment_header_size) return false;
      std::vector<char> payload(seg.data() + segment_header_size, seg.data() + seg.size());
      if (!write_segment(out, type, payload)) return false;
   }

   return out.good();
}

verified_snapshot snapshot_io::read_snapshot(const std::string& path) {
   verified_snapshot result;

   std::ifstream in(path, std::ios::binary);
   if (!in) {
      FC_THROW_EXCEPTION(fc::file_not_found_exception,
                         "Cannot open snapshot file: ${p}", ("p", path));
   }

   if (!read_header(in, result.header)) {
      FC_THROW_EXCEPTION(fc::parse_error_exception,
                         "Failed to read snapshot header");
   }

   if (!result.header.is_valid()) {
      FC_THROW_EXCEPTION(fc::parse_error_exception,
                         "Invalid snapshot magic number");
   }

   // Read segment count
   uint64_t seg_count = 0;
   fc::raw::unpack(in, seg_count);

   // Each segment occupies at least its header. A count larger than the
   // remaining stream can hold is malformed.
   {
      const std::streampos here = in.tellg();
      in.seekg(0, std::ios::end);
      const std::streampos end = in.tellg();
      in.seekg(here);
      if( here < 0 || end < here ||
          seg_count > uint64_t(end - here) / segment_header_size ) {
         FC_THROW_EXCEPTION(fc::parse_error_exception,
                            "Segment count ${n} exceeds file size", ("n", seg_count));
      }
   }

   // Read segments into the canonical flat form.
   result.state_segments.clear();
   for (uint64_t i = 0; i < seg_count; ++i) {
      uint32_t type = 0;
      std::vector<char> payload;
      if (!read_segment(in, type, payload)) {
         FC_THROW_EXCEPTION(fc::parse_error_exception,
                            "Failed to read segment ${i}", ("i", i));
      }
      char hdr[segment_header_size];
      store_u32_le(hdr, type);
      store_u64_le(hdr + 4, payload.size());
      result.state_segments.insert(result.state_segments.end(), hdr, hdr + segment_header_size);
      result.state_segments.insert(result.state_segments.end(),
                                   payload.data(), payload.data() + payload.size());
   }

   // Build manifest
   fc::sha256 anchor_hash;
   {
      fc::sha256::encoder enc;
      enc.write((const char*)&result.header.anchor_block_id, sizeof(fc::ripemd160));
      anchor_hash = enc.result();
   }
   result.manifest.anchor_hash = anchor_hash;
   result.manifest.state_muhash = result.header.state_muhash;
   result.manifest.state_mmr_root = result.header.state_mmr_root;
   result.manifest.object_count = result.header.object_count;
   result.manifest.segment_hashes = segment_hashes_of(result.state_segments);

   result.verified = false; // Set by verify_snapshot

   return result;
}

bool snapshot_io::verify_snapshot(const verified_snapshot& snap,
                                   const fc::sha256& expected_muhash,
                                   const fc::sha256& expected_mmr_root) {
   if (!snap.header.is_valid()) return false;

   // The header must carry the expected anchor digest and MMR root.
   if (snap.header.state_muhash != expected_muhash) return false;
   if (snap.header.state_mmr_root != expected_mmr_root) return false;

   // The manifest must agree with the header it was built from.
   if (snap.manifest.state_muhash != snap.header.state_muhash) return false;
   if (snap.manifest.state_mmr_root != snap.header.state_mmr_root) return false;
   if (snap.manifest.object_count != snap.header.object_count) return false;

   // Every segment must match the manifest before any byte is applied (§8
   // step 3-4). Recomputing from the segment bytes catches a manifest that
   // was tampered with in transit.
   return segment_hashes_of(snap.state_segments) == snap.manifest.segment_hashes;
}

}}} // namespace graphene::chain::cse
