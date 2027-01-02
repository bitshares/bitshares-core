#pragma once
#include <graphene/chain/p2p_history_manifest.hpp>
#include <graphene/chain/database.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/io/raw.hpp>
#include <functional>
#include <string>
#include <vector>

namespace graphene { namespace chain {

/// Result of fetching and verifying one chunk. On success, canonical_blocks
/// holds the reassembled uncompressed signed_block bytes for every block in
/// (start_height, end_height], ready to be fed to database::push_block.
struct chunk_fetch_result
{
   bool            success = false;
   std::string     error;
   std::vector<char> canonical_blocks; // reassembled, uncompressed
   uint32_t        blocks_verified = 0;
};

// Callback to obtain a chunk manifest from a peer. Returns boost::none if the
// peer does not have this chunk (caller may try another peer).
using fetch_manifest_fn = std::function< optional<chunk_manifest>( uint32_t start_height,
                                                                   uint32_t end_height ) >;

// Callback to obtain one segment's stored (codec) bytes from a peer. The
// callback is responsible for multi-peer retry; it returns boost::none only
// when every peer has been exhausted.
using fetch_segment_fn = std::function< optional<std::vector<char>>( uint32_t start_height,
                                                                     uint32_t end_height,
                                                                     uint32_t segment_index ) >;

// Fetch the manifest for a chunk and verify its internal consistency
// (contiguous segment indices, block_count matches). Does not verify chunk_hash
// (that requires the segment bytes). Returns boost::none on any failure.
optional<chunk_manifest> fetch_and_verify_manifest( database& db,
                                                    const fc::sha256& chain_id,
                                                    uint32_t start_height,
                                                    uint32_t end_height,
                                                    fetch_manifest_fn fetch_manifest );

// Fetch every segment of a manifest, verify each segment's SHA256 and the
// chunk's overall hash, and return the reassembled canonical block bytes.
// Fails closed on the first mismatch (tampered segment, wrong hash, missing
// segment). The receiver must still run each block through database::push_block
// before accepting it as canonical (PH-G13).
chunk_fetch_result fetch_and_verify_chunk( const chunk_manifest& manifest,
                                           fetch_segment_fn fetch_segment );

} }
