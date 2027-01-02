/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * P2P history compression tests (P2P_HISTORY_SPEC.md PH-4).
 *
 * Exercises compress_segment()/decompress_segment() round-trips and confirms
 * zlib produces smaller output than raw for compressible block-like data.
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/p2p_history_packager.hpp>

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

} // anonymous namespace

int main()
{
   // Compressible block-like data: repeated header-ish structure.
   std::vector<char> compressible;
   compressible.resize( 100000, '\0' );
   for( size_t i = 0; i < compressible.size(); i += 9 )
   {
      compressible[i] = 'A';
      compressible[i + 1] = 'B';
      compressible[i + 2] = 'C';
   }

   // --- PH-4: raw codec round-trips unchanged ---
   {
      auto stored = compress_segment( compressible, segment_codec_raw );
      check( stored == compressible, "raw compress_segment is identity" );
      auto raw = decompress_segment( stored, segment_codec_raw );
      check( raw == compressible, "raw decompress_segment is identity" );
   }

   // --- PH-4: zlib round-trips exactly ---
   {
      auto stored = compress_segment( compressible, segment_codec_zlib );
      check( stored != compressible, "zlib actually compresses" );
      auto raw = decompress_segment( stored, segment_codec_zlib );
      check( raw == compressible, "zlib round-trip preserves bytes exactly" );
   }

   // --- PH-4: zlib is smaller than raw for compressible data ---
   {
      auto raw_bytes = compress_segment( compressible, segment_codec_raw );
      auto zlib_bytes = compress_segment( compressible, segment_codec_zlib );
      check( zlib_bytes.size() < raw_bytes.size(),
             "zlib output is smaller than raw output" );
   }

   // --- PH-4: incompressible data round-trips through zlib ---
   {
      std::vector<char> randomish( 50000 );
      for( size_t i = 0; i < randomish.size(); ++i )
         randomish[i] = static_cast<char>( ( i * 31 + 7 ) & 0xFF );
      auto stored = compress_segment( randomish, segment_codec_zlib );
      auto raw = decompress_segment( stored, segment_codec_zlib );
      check( raw == randomish, "zlib round-trip preserves incompressible bytes" );
   }

   if( failures == 0 )
   {
      std::printf( "\nAll p2p history compression tests passed.\n" );
      fflush( stdout );
      return 0;
   }
   std::printf( "\n%d test(s) FAILED.\n", failures );
   fflush( stdout );
   return 1;
}
