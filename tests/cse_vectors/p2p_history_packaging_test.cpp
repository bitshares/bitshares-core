/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * P2P history packaging tests (P2P_HISTORY_SPEC.md PH-1, PH-2).
 *
 * Exercises the block_database raw read accessor, the chunk packager, and the
 * segment reader using a standalone block_database (no full database open
 * required).
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/block_database.hpp>
#include <graphene/chain/p2p_history_packager.hpp>
#include <graphene/protocol/block.hpp>

#include <boost/endian/conversion.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/filesystem.hpp>
#include <fc/io/raw.hpp>

#include <cstdio>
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

block_id_type block_id_with_num( uint32_t n )
{
   block_id_type id;
   id._hash[0] = boost::endian::endian_reverse( n );
   id._hash[1] = 0;
   id._hash[2] = 0;
   id._hash[3] = 0;
   id._hash[4] = 0;
   return id;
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

   // --- PH-1: raw block read accessor returns packed bytes ---
   {
      block_database bdb;
      bdb.open( tmp.path() / "blockdb" );

      std::vector< graphene::protocol::signed_block > blocks;
      block_id_type previous;
      for( uint32_t n = 1; n <= 5; ++n )
      {
         blocks.push_back( make_block( n, previous ) );
         const auto id = blocks.back().id();
         bdb.store( id, blocks.back() );
         previous = id;
      }

      for( uint32_t n = 1; n <= 5; ++n )
      {
         auto raw = bdb.fetch_raw_block( n );
         check( raw && *raw == fc::raw::pack( blocks[n - 1] ),
                "fetch_raw_block returns packed block bytes" );
      }

      // Pruning a block (size zeroed) makes fetch_raw_block return none.
      bdb.prune_below( 4 ); // prunes blocks 1,2,3
      check( !bdb.fetch_raw_block( 3 ), "pruned block returns none from fetch_raw_block" );
      check( !!bdb.fetch_raw_block( 4 ), "block 4 still readable after prune_below(4)" );
      check( !!bdb.fetch_raw_block( 5 ), "block 5 still readable after prune_below(4)" );
   }

   // --- PH-1: raw_block_pos_and_size exposes index metadata ---
   {
      block_database b2;
      b2.open( tmp.path() / "blockdb2" );
      block_id_type previous;
      auto b = make_block( 1, previous );
      b2.store( b.id(), b );
      auto info = b2.raw_block_pos_and_size( 1 );
      check( info && info->block_size == fc::raw::pack( b ).size(),
             "raw_block_pos_and_size reports block_size" );
      check( info && info->block_id == b.id(), "raw_block_pos_and_size reports block_id" );
      check( !b2.raw_block_pos_and_size( 2 ), "raw_block_pos_and_size none for absent block" );
   }

   // --- PH-2: package_chunk assembles segments and chunk_hash ---
   {
      block_database b3;
      b3.open( tmp.path() / "blockdb3" );
      std::vector< graphene::protocol::signed_block > blocks;
      block_id_type previous;
      for( uint32_t n = 1; n <= 6; ++n )
      {
         blocks.push_back( make_block( n, previous ) );
         b3.store( blocks.back().id(), blocks.back() );
         previous = blocks.back().id();
      }

      // Chunk covering blocks 1..6 (start_height=0 exclusive, end=6 inclusive)
      chunk_package pkg = package_chunk( b3, 0, 0, 6, segment_codec_raw, 512 * 1024 );
      check( pkg.start_height == 0 && pkg.end_height == 6, "chunk heights recorded" );
      check( pkg.block_count == 6, "chunk block_count" );
      check( pkg.end_block_id == blocks.back().id(), "chunk end_block_id" );

      // chunk_hash is SHA256 over canonical uncompressed concatenation
      fc::sha256::encoder expected;
      for( const auto& blk : blocks )
      {
         auto packed = fc::raw::pack( blk );
         expected.write( packed.data(), packed.size() );
      }
      check( pkg.chunk_hash == expected.result(), "chunk_hash matches canonical concatenation" );

      // At least one segment; every segment covers whole blocks in range
      check( !pkg.segments.empty(), "chunk has at least one segment" );
      uint32_t total_seg_blocks = 0;
      for( const auto& s : pkg.segments )
      {
         total_seg_blocks += s.block_count;
         check( s.codec == segment_codec_raw, "segment codec is raw" );
         check( s.uncompressed_size == s.stored_size, "raw segment stored == uncompressed" );
      }
      check( total_seg_blocks == 6, "segments account for all blocks" );
   }

   // --- PH-2: package_chunk fails closed on a gap in the range ---
   {
      block_database b4;
      b4.open( tmp.path() / "blockdb4" );
      // block 1 at position 1, block 3 at position 3, position 2 empty
      auto b1 = make_block( 1, block_id_type() );
      b4.store( b1.id(), b1 );
      auto b3 = make_block( 3, block_id_with_num( 2 ) ); // previous embeds 2 -> block_num 3
      b4.store( b3.id(), b3 );
      bool threw = false;
      try
      {
         package_chunk( b4, 0, 0, 3, segment_codec_raw, 512 * 1024 );
      }
      catch( const fc::exception& )
      {
         threw = true;
      }
      check( threw, "package_chunk throws on missing block in range" );
   }

   // --- PH-2: read_canonical_blocks stops at first gap ---
   {
      block_database b5;
      b5.open( tmp.path() / "blockdb5" );
      block_id_type previous;
      auto b1 = make_block( 1, previous );
      b5.store( b1.id(), b1 );
      previous = b1.id();
      auto b2 = make_block( 2, previous );
      b5.store( b2.id(), b2 );

      auto res = read_canonical_blocks( b5, 1, 2 );
      std::vector<char> expected;
      {
         auto p1 = fc::raw::pack( b1 );
         expected.insert( expected.end(), p1.begin(), p1.end() );
         auto p2 = fc::raw::pack( b2 );
         expected.insert( expected.end(), p2.begin(), p2.end() );
      }
      check( res.first && *res.first == expected,
             "read_canonical_blocks concatenates blocks 1..2" );
      check( res.second == 2, "read_canonical_blocks last_available = 2" );

      // Block 3 missing: stops at 2
      auto res2 = read_canonical_blocks( b5, 1, 5 );
      check( res2.first && *res2.first == expected,
             "read_canonical_blocks stops at gap" );
      check( res2.second == 2, "read_canonical_blocks last_available at gap" );
   }

   if( failures == 0 )
   {
      std::printf( "\nAll p2p history packaging tests passed.\n" );
      fflush( stdout );
      return 0;
   }
   std::printf( "\n%d test(s) FAILED.\n", failures );
   fflush( stdout );
   return 1;
}
