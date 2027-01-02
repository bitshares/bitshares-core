/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * P2P history client tests (P2P_HISTORY_SPEC.md PH-8).
 *
 * Exercises fetch_and_verify_chunk() with mock fetch_segment callbacks,
 * covering valid transfer, tampered segment rejection, missing segment, and
 * chunk-hash mismatch. The callbacks stand in for P2P peers; multi-peer retry
 * is the callback's responsibility.
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/block_database.hpp>
#include <graphene/chain/p2p_history_client.hpp>
#include <graphene/chain/p2p_history_manifest.hpp>
#include <graphene/chain/p2p_history_packager.hpp>
#include <graphene/protocol/block.hpp>

#include <fc/crypto/sha256.hpp>
#include <fc/filesystem.hpp>

#include <cstdio>
#include <functional>
#include <vector>

using namespace graphene::chain;

namespace {

int failures = 0;

void check( bool cond, const char* msg )
{
   if( cond )
   {
      std::printf( "PASS: %s\n", msg );
      fflush( stdout );
   }
   else
   {
      std::printf( "FAIL: %s\n", msg );
      ++failures;
      fflush( stdout );
   }
}

graphene::protocol::signed_block make_block( uint32_t num, block_id_type previous )
{
   graphene::protocol::signed_block b;
   b.previous = previous;
   b.timestamp = fc::time_point_sec( 1000 + num );
   return b;
}

} // anonymous namespace

int main()
{
   fc::temp_directory tmp;
   block_database bdb;
   bdb.open( tmp.path() / "blockdb" );

   std::vector< graphene::protocol::signed_block > blocks;
   block_id_type previous;
   for( uint32_t n = 1; n <= 3; ++n )
   {
      blocks.push_back( make_block( n, previous ) );
      bdb.store( blocks.back().id(), blocks.back() );
      previous = blocks.back().id();
   }

   chunk_package pkg = package_chunk( bdb, 0, 0, 3, segment_codec_raw, 32 );
   chunk_manifest manifest = generate_manifest( pkg, fc::sha256() );
   check( pkg.segments.size() > 1, "tiny max_segment_size yields multiple segments" );

   // Pre-fetch the real stored segment bytes so the mock can serve them.
   std::vector< std::vector<char> > stored_segments;
   for( const auto& seg : manifest.segments )
   {
      auto stored = segment_bytes( bdb, seg );
      check( !!stored, "segment_bytes returns stored bytes" );
      if( stored )
         stored_segments.push_back( *stored );
   }

   // --- PH-8: valid chunk fetches and verifies ---
   {
      auto fetch = [&]( uint32_t, uint32_t, uint32_t index ) -> optional<std::vector<char>> {
         if( index < stored_segments.size() )
            return stored_segments[index];
         return optional<std::vector<char>>();
      };
      auto result = fetch_and_verify_chunk( manifest, fetch );
      check( result.success, "valid chunk verifies and transfers" );
      check( result.blocks_verified == manifest.block_count, "all blocks verified" );

      // Reassembled canonical bytes equal direct concatenation of raw blocks
      std::vector<char> expected;
      for( const auto& blk : blocks )
      {
         auto packed = fc::raw::pack( blk );
         expected.insert( expected.end(), packed.begin(), packed.end() );
      }
      check( result.canonical_blocks == expected, "canonical_blocks match raw block concat" );
   }

   // --- PH-8: tampered segment (stored bytes altered) is rejected ---
   {
      auto stored = stored_segments[0];
      stored[0] ^= 0xFF; // corrupt one byte
      auto fetch = [&]( uint32_t, uint32_t, uint32_t index ) -> optional<std::vector<char>> {
         if( index == 0 )
            return stored;
         if( index < stored_segments.size() )
            return stored_segments[index];
         return optional<std::vector<char>>();
      };
      auto result = fetch_and_verify_chunk( manifest, fetch );
      check( !result.success, "tampered segment is rejected" );
      check( result.error.find( "hash" ) != std::string::npos, "tamper error mentions hash" );
   }

   // --- PH-8: missing segment is rejected ---
   {
      auto fetch = [&]( uint32_t, uint32_t, uint32_t index ) -> optional<std::vector<char>> {
         if( index == 0 )
            return stored_segments[0];
         return optional<std::vector<char>>(); // segment 1 unavailable
      };
      auto result = fetch_and_verify_chunk( manifest, fetch );
      check( !result.success, "missing segment is rejected" );
      check( result.error.find( "unavailable" ) != std::string::npos,
             "missing segment error mentions unavailable" );
   }

   // --- PH-8: wrong chunk_hash is rejected ---
   {
      chunk_manifest bad = manifest;
      bad.chunk_hash = fc::sha256();
      auto fetch = [&]( uint32_t, uint32_t, uint32_t index ) -> optional<std::vector<char>> {
         if( index < stored_segments.size() )
            return stored_segments[index];
         return optional<std::vector<char>>();
      };
      auto result = fetch_and_verify_chunk( bad, fetch );
      check( !result.success, "wrong chunk_hash is rejected" );
   }

   if( failures == 0 )
   {
      std::printf( "\nAll p2p history client tests passed.\n" );
      fflush( stdout );
      return 0;
   }
   std::printf( "\n%d test(s) FAILED.\n", failures );
   fflush( stdout );
   return 1;
}
