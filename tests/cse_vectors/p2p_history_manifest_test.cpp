/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * P2P history manifest tests (P2P_HISTORY_SPEC.md PH-3).
 *
 * Exercises generate_manifest() and verify_manifest(), including tamper
 * detection. Uses a standalone block_database.
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/block_database.hpp>
#include <graphene/chain/p2p_history_manifest.hpp>
#include <graphene/chain/p2p_history_packager.hpp>
#include <graphene/protocol/block.hpp>

#include <fc/crypto/sha256.hpp>
#include <fc/filesystem.hpp>

#include <cstdio>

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
   for( uint32_t n = 1; n <= 4; ++n )
   {
      blocks.push_back( make_block( n, previous ) );
      bdb.store( blocks.back().id(), blocks.back() );
      previous = blocks.back().id();
   }

   chunk_package pkg = package_chunk( bdb, 0, 0, 4, segment_codec_raw, 32 );
   chunk_manifest manifest = generate_manifest( pkg, fc::sha256() );
   check( pkg.segments.size() > 1, "tiny max_segment_size yields multiple segments" );

   // --- PH-3: manifest round-trips through verify_manifest ---
   {
      check( verify_manifest( bdb, manifest ), "verify_manifest accepts a valid manifest" );
   }

   // --- PH-3: tampered segment hash is rejected ---
   {
      chunk_manifest bad = manifest;
      if( !bad.segments.empty() )
         bad.segments[0].segment_hash = fc::sha256(); // zero hash != real
      check( !verify_manifest( bdb, bad ), "verify_manifest rejects tampered segment_hash" );
   }

   // --- PH-3: tampered chunk hash is rejected ---
   {
      chunk_manifest bad = manifest;
      bad.chunk_hash = fc::sha256();
      check( !verify_manifest( bdb, bad ), "verify_manifest rejects tampered chunk_hash" );
   }

   // --- PH-3: non-contiguous segment indices are rejected ---
   {
      chunk_manifest bad = manifest;
      if( bad.segments.size() > 1 )
         bad.segments[1].segment_index = 99;
      check( !verify_manifest( bdb, bad ), "verify_manifest rejects non-contiguous segment indices" );
   }

   // --- PH-3: wrong block_count is rejected ---
   {
      chunk_manifest bad = manifest;
      bad.block_count = manifest.block_count + 1;
      check( !verify_manifest( bdb, bad ), "verify_manifest rejects wrong block_count" );
   }

   // --- PH-3: empty segments rejected ---
   {
      chunk_manifest empty;
      check( !verify_manifest( bdb, empty ), "verify_manifest rejects empty segments" );
   }

   if( failures == 0 )
   {
      std::printf( "\nAll p2p history manifest tests passed.\n" );
      fflush( stdout );
      return 0;
   }
   std::printf( "\n%d test(s) FAILED.\n", failures );
   fflush( stdout );
   return 1;
}
