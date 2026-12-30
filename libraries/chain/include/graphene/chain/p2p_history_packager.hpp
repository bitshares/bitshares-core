#pragma once
#include <graphene/chain/block_database.hpp>
#include <graphene/chain/database.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/io/raw.hpp>
#include <cstdint>
#include <vector>

namespace graphene { namespace chain {

/// Codec applied to a segment's stored (wire) bytes. Chunk identity is always
/// computed over canonical uncompressed bytes, so changing codec never changes
/// chunk_hash.
enum segment_codec : uint8_t
{
   segment_codec_raw   = 0,
   segment_codec_zlib  = 1,
   segment_codec_zstd  = 2
};

/// Compress `raw` using `codec`. Raw and zlib are always available; zstd
/// throws fc::exception unless zstd is linked.
vector<char> compress_segment( const vector<char>& raw, segment_codec codec );

/// Decompress `stored` (produced by compress_segment) back to canonical bytes.
vector<char> decompress_segment( const vector<char>& stored, segment_codec codec );

/// Metadata for one segment inside a chunk. The segment payload itself is
/// re-read from the block log on demand (segment_bytes()) so the packager does
/// not need to hold an entire chunk in memory.
struct segment_info
{
   uint32_t      segment_index = 0;   // index within the chunk
   uint32_t      start_height = 0;    // inclusive
   uint32_t      end_height = 0;      // inclusive
   uint32_t      block_count = 0;
   uint64_t      stored_size = 0;     // byte length of stored (codec) bytes on wire
   uint64_t      uncompressed_size = 0;
   segment_codec codec = segment_codec_raw;
   fc::sha256    segment_hash;        // SHA256 over stored bytes
};

/// A packaged chunk of historical blocks aligned to maintenance-boundary
/// anchors. Covers block numbers (start_height, end_height].
struct chunk_package
{
   uint32_t      chunk_index = 0;
   uint32_t      start_height = 0;    // anchor height at chunk start (exclusive)
   uint32_t      end_height = 0;      // anchor height at chunk end (inclusive)
   block_id_type start_block_id;      // id of block at start_height (zero for genesis chunk)
   block_id_type end_block_id;        // id of block at end_height
   uint32_t      block_count = 0;
   fc::sha256    chunk_hash;          // SHA256 over canonical uncompressed concatenation
   std::vector<segment_info> segments;
};

/// Read the packed bytes for every block in [first, last] and return them as
/// one contiguous canonical buffer. Missing/pruned entries stop iteration and
/// return boost::none with `last_available` set to the highest block read.
std::pair< optional<std::vector<char>>, uint32_t >
read_canonical_blocks( block_database& bdb, uint32_t first, uint32_t last );

/// Package blocks (start_height, end_height] into segments and a chunk.
/// Segments contain whole blocks and are capped at max_segment_size stored
/// bytes (an individual block larger than the target still gets its own
/// segment). chunk_hash is computed over canonical uncompressed bytes.
chunk_package package_chunk( block_database& bdb,
                             uint32_t chunk_index,
                             uint32_t start_height,
                             uint32_t end_height,
                             segment_codec codec = segment_codec_raw,
                             uint64_t max_segment_size = 512 * 1024 );

/// Re-read and return the stored (codec) bytes for one segment, reassembled
/// from the block log and compressed per seg.codec.
optional<std::vector<char>> segment_bytes( block_database& bdb, const segment_info& seg );

/// Return the decompressed canonical raw bytes for one segment.
optional<std::vector<char>> segment_raw_bytes( block_database& bdb, const segment_info& seg );

/// Return the packed raw bytes for a single block, or boost::none if pruned.
optional<std::vector<char>> block_raw_bytes( block_database& bdb, uint32_t block_num );

} }
