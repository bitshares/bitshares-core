#include <graphene/chain/p2p_history_client.hpp>
#include <fc/crypto/sha256.hpp>

namespace graphene { namespace chain {

optional<chunk_manifest> fetch_and_verify_manifest( database& db,
                                                    const fc::sha256& chain_id,
                                                    uint32_t start_height,
                                                    uint32_t end_height,
                                                    fetch_manifest_fn fetch_manifest )
{
   if( end_height <= start_height )
      return optional<chunk_manifest>();

   auto manifest = fetch_manifest( start_height, end_height );
   if( !manifest )
      return optional<chunk_manifest>();

   // The manifest must describe exactly the chunk we asked for.
   if( manifest->start_height != start_height || manifest->end_height != end_height )
      return optional<chunk_manifest>();
   if( manifest->chain_id != chain_id )
      return optional<chunk_manifest>();
   if( manifest->segments.empty() )
      return optional<chunk_manifest>();

   // Segment indices must be contiguous starting at 0.
   uint32_t expected_index = 0;
   uint32_t block_count = 0;
   for( const auto& seg : manifest->segments )
   {
      if( seg.segment_index != expected_index )
         return optional<chunk_manifest>();
      ++expected_index;
      block_count += seg.block_count;
   }
   if( block_count != manifest->block_count )
      return optional<chunk_manifest>();

   // Best-effort anchor binding (PH-9): if the endpoint blocks are present in
   // our log, their ids must match the manifest (ties the chunk to the chain).
   try
   {
      if( auto info = db.raw_block_pos_and_size( end_height ) )
         if( info->block_size > 0 && info->block_id != manifest->end_block_id )
            return optional<chunk_manifest>();
      if( start_height > 0 )
         if( auto info = db.raw_block_pos_and_size( start_height ) )
            if( info->block_size > 0 && info->block_id != manifest->start_block_id )
               return optional<chunk_manifest>();
   }
   catch( const fc::exception& )
   {
      return optional<chunk_manifest>();
   }

   return manifest;
}

chunk_fetch_result fetch_and_verify_chunk( const chunk_manifest& manifest,
                                           fetch_segment_fn fetch_segment )
{
   chunk_fetch_result result;
   result.blocks_verified = 0;

   if( manifest.segments.empty() )
   {
      result.error = "manifest has no segments";
      return result;
   }

   fc::sha256::encoder chunk_enc; // hashes canonical uncompressed bytes
   std::vector<char> canonical;
   uint32_t total_blocks = 0;

   for( const auto& seg : manifest.segments )
   {
      auto stored = fetch_segment( manifest.start_height, manifest.end_height,
                                   seg.segment_index );
      if( !stored )
      {
         result.error = "segment " + std::to_string( seg.segment_index ) +
                        " unavailable from all peers";
         return result;
      }

      // Per-segment integrity over stored (codec) bytes.
      if( stored->size() != seg.stored_size )
      {
         result.error = "segment " + std::to_string( seg.segment_index ) +
                        " stored size mismatch";
         return result;
      }
      {
         fc::sha256::encoder seg_enc;
         seg_enc.write( stored->data(), stored->size() );
         if( seg_enc.result() != seg.segment_hash )
         {
            result.error = "segment " + std::to_string( seg.segment_index ) +
                           " hash mismatch (tampered or corrupt)";
            return result;
         }
      }

      // Chunk hash over canonical uncompressed bytes.
      auto raw = decompress_segment( *stored, seg.codec );
      if( raw.size() != seg.uncompressed_size )
      {
         result.error = "segment " + std::to_string( seg.segment_index ) +
                        " uncompressed size mismatch";
         return result;
      }
      chunk_enc.write( raw.data(), raw.size() );
      canonical.insert( canonical.end(), raw.begin(), raw.end() );
      total_blocks += seg.block_count;
   }

   if( chunk_enc.result() != manifest.chunk_hash )
   {
      result.error = "chunk hash mismatch (tampered or corrupt)";
      return result;
   }
   if( total_blocks != manifest.block_count )
   {
      result.error = "block count mismatch";
      return result;
   }

   result.success = true;
   result.canonical_blocks = std::move( canonical );
   result.blocks_verified = total_blocks;
   return result;
}

} }
