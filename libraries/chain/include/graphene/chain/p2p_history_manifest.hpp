#pragma once
#include <graphene/chain/p2p_history_packager.hpp>
#include <fc/crypto/sha256.hpp>
#include <cstdint>
#include <vector>

namespace graphene { namespace chain {

/// Transport manifest for one chunk of historical blocks. The manifest is
/// authenticated by the receiver against the chunk's segment bytes; chunk_hash
/// is pinned over canonical uncompressed bytes (PH-G15).
struct chunk_manifest
{
   uint32_t      version = 1;
   fc::sha256    chain_id;            // identifies the network/genesis
   uint32_t      chunk_index = 0;
   uint32_t      start_height = 0;
   uint32_t      end_height = 0;
   block_id_type start_block_id;
   block_id_type end_block_id;
   uint32_t      block_count = 0;
   fc::sha256    chunk_hash;          // SHA256 over canonical uncompressed bytes
   std::vector<segment_info> segments;
};

/// Build a manifest from a packaged chunk.
chunk_manifest generate_manifest( const chunk_package& pkg,
                                  const fc::sha256& chain_id );

/// Verify a manifest by re-reading every segment from the block log and
/// recomputing per-segment hashes and chunk_hash. Returns false (never throws)
/// on any mismatch so the caller can fail closed.
bool verify_manifest( block_database& bdb, const chunk_manifest& manifest );

} }
