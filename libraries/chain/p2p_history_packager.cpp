#include <graphene/chain/p2p_history_packager.hpp>
#include <graphene/chain/anchor_object.hpp>
#include <fc/compress/zlib.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>
#include <cstring>
#include <cstdlib>

// miniz.c is compiled into libfc (via zlib.cpp). tinfl_decompress_mem_to_heap
// has C linkage when miniz.c is compiled as C++, so declare it here and link
// against libfc rather than re-including miniz.c (which would duplicate symbols).
extern "C" void* tinfl_decompress_mem_to_heap( const void* pSrc_buf,
                                               size_t src_buf_len,
                                               size_t* pOut_len,
                                               int flags );
namespace {
const int TINFL_FLAG_PARSE_ZLIB_HEADER = 1;
}

namespace graphene { namespace chain {

vector<char> compress_segment( const vector<char>& raw, segment_codec codec )
{
   switch( codec )
   {
      case segment_codec_raw:
         return raw;
      case segment_codec_zlib:
      {
         std::string compressed = fc::zlib_compress( std::string( raw.begin(), raw.end() ) );
         return vector<char>( compressed.begin(), compressed.end() );
      }
      case segment_codec_zstd:
         FC_THROW_EXCEPTION( fc::exception, "zstd codec is not linked" );
   }
   FC_THROW_EXCEPTION( fc::exception, "unknown segment codec" );
}

vector<char> decompress_segment( const vector<char>& stored, segment_codec codec )
{
   switch( codec )
   {
      case segment_codec_raw:
         return stored;
      case segment_codec_zlib:
      {
         size_t out_len = 0;
         void* out = tinfl_decompress_mem_to_heap( stored.data(), stored.size(),
                                                   &out_len, TINFL_FLAG_PARSE_ZLIB_HEADER );
         if( !out )
            FC_THROW_EXCEPTION( fc::exception, "zlib decompression failed" );
         vector<char> result( static_cast<const char*>( out ), static_cast<const char*>( out ) + out_len );
         std::free( out );
         return result;
      }
      case segment_codec_zstd:
         FC_THROW_EXCEPTION( fc::exception, "zstd codec is not linked" );
   }
   FC_THROW_EXCEPTION( fc::exception, "unknown segment codec" );
}

optional<vector<char>> block_raw_bytes( block_database& bdb, uint32_t block_num )
{
   return bdb.fetch_raw_block( block_num );
}

std::pair< optional<vector<char>>, uint32_t >
read_canonical_blocks( block_database& bdb, uint32_t first, uint32_t last )
{
   vector<char> buffer;
   uint32_t last_available = 0;
   bool any_read = false;

   for( uint32_t num = first; num <= last; ++num )
   {
      auto bytes = bdb.fetch_raw_block( num );
      if( !bytes )
         break; // gap: pruned or missing
      const auto& b = *bytes;
      buffer.insert( buffer.end(), b.begin(), b.end() );
      last_available = num;
      any_read = true;
   }

   if( !any_read )
      return { optional<vector<char>>(), 0 };
   return { optional<vector<char>>( std::move( buffer ) ), last_available };
}

chunk_package package_chunk( block_database& bdb,
                             uint32_t chunk_index,
                             uint32_t start_height,
                             uint32_t end_height,
                             segment_codec codec,
                             uint64_t max_segment_size )
{
   chunk_package pkg;
   pkg.chunk_index = chunk_index;
   pkg.start_height = start_height;
   pkg.end_height = end_height;

   if( end_height <= start_height )
      return pkg; // empty range

   // Endpoints must be present in the durable block log. start_block_id is the
   // id of the block at start_height (zero for a genesis chunk whose start is
   // block 0); end_block_id is the id of the final block.
   if( start_height > 0 )
   {
      auto info = bdb.raw_block_pos_and_size( start_height );
      if( info && info->block_size > 0 )
         pkg.start_block_id = info->block_id;
   }
   auto end_info = bdb.raw_block_pos_and_size( end_height );
   if( !end_info || end_info->block_size == 0 )
      FC_THROW_EXCEPTION( fc::key_not_found_exception,
                          "end block ${n} is not present in the block log", ("n", end_height) );
   pkg.end_block_id = end_info->block_id;

   fc::sha256::encoder chunk_enc; // hashes canonical uncompressed bytes
   segment_info cur;
   cur.segment_index = 0;
   cur.start_height = start_height + 1;
   cur.codec = codec;
   vector<char> cur_bytes;
   bool have_cur = false;

   auto finalize_segment = [&]()
   {
      if( !have_cur || cur.block_count == 0 )
         return;
      cur.end_height = (uint32_t)( cur.start_height + cur.block_count - 1 );
      vector<char> stored = compress_segment( cur_bytes, codec );
      cur.stored_size = stored.size();
      cur.uncompressed_size = cur_bytes.size();
      {
         fc::sha256::encoder seg_enc;
         seg_enc.write( stored.data(), stored.size() );
         cur.segment_hash = seg_enc.result();
      }
      pkg.segments.push_back( cur );
      cur = segment_info();
      cur.segment_index = (uint32_t)pkg.segments.size(); // next index
      cur.codec = codec;
      cur_bytes.clear();
      cur_bytes.shrink_to_fit();
      have_cur = false;
   };

   for( uint32_t num = start_height + 1; num <= end_height; ++num )
   {
      auto bytes = bdb.fetch_raw_block( num );
      if( !bytes )
         FC_THROW_EXCEPTION( fc::key_not_found_exception,
                             "block ${n} in chunk range is missing or pruned", ("n", num) );
      const auto& b = *bytes;

      if( !have_cur )
      {
         cur = segment_info();
         cur.segment_index = (uint32_t)pkg.segments.size();
         cur.start_height = num;
         cur.codec = codec;
         have_cur = true;
      }

      // Whole blocks are never split across segments. If this block alone
      // exceeds the target it still gets its own segment.
      if( !cur_bytes.empty() &&
          cur_bytes.size() + b.size() > max_segment_size )
      {
         finalize_segment();
         cur_bytes.clear();
         have_cur = false;
         // re-process this block in a fresh segment
         --num;
         continue;
      }

      // chunk hash over canonical uncompressed bytes (independent of codec),
      // written exactly once per block when it is added to the current segment
      chunk_enc.write( b.data(), b.size() );

      cur_bytes.insert( cur_bytes.end(), b.begin(), b.end() );
      cur.block_count++;
   }

   // finalize last segment
   if( have_cur && !cur_bytes.empty() )
   {
      finalize_segment();
   }

   pkg.chunk_hash = chunk_enc.result();
   pkg.block_count = 0;
   for( const auto& s : pkg.segments )
      pkg.block_count += s.block_count;

   return pkg;
}

optional<vector<char>> segment_bytes( block_database& bdb, const segment_info& seg )
{
   auto result = read_canonical_blocks( bdb, seg.start_height, seg.end_height );
   if( !result.first )
      return optional<vector<char>>();
   return compress_segment( *result.first, seg.codec );
}

optional<vector<char>> segment_raw_bytes( block_database& bdb, const segment_info& seg )
{
   return read_canonical_blocks( bdb, seg.start_height, seg.end_height ).first;
}

} }
