/*
 * Copyright (c) 2026 BitShares contributors.
 *
 * The MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/*
 * BSIP PQ-C-1 measurements: the time database::compute_pq_state_hash() takes, and an estimate
 * for mainnet.
 *
 *   PQ_STATE_BENCH_ACCOUNTS  synthetic accounts to add (default 200000); each brings an
 *                            account, its statistics and two balances, as on mainnet
 *   PQ_STATE_COUNTS          optional file with "space.type count" lines (live objects per
 *                            type, e.g. from pq_state_object_counts.py) for the estimate
 *
 * Run: tests/performance_test -t pq_state_hash_benchmark --log_level=message
 */
#include <graphene/chain/database.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>

#include <fc/io/fstream.hpp>

#include <database_fixture.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {
   struct type_stats { uint64_t objects = 0; uint64_t bytes = 0; };
   using type_key = std::pair<uint8_t, uint8_t>;

   uint64_t env_or( const char* name, uint64_t fallback )
   {
      const char* v = std::getenv( name );
      return v != nullptr ? std::strtoull( v, nullptr, 10 ) : fallback;
   }

   std::string key_name( const type_key& k )
   {
      return std::to_string( k.first ) + "." + std::to_string( k.second );
   }
}

BOOST_FIXTURE_TEST_SUITE( pq_state_hash_benchmarks, database_fixture )

BOOST_AUTO_TEST_CASE( pq_state_hash_benchmark )
{ try {
   const uint64_t accounts = env_or( "PQ_STATE_BENCH_ACCOUNTS", 200000 );
   ACTORS( (registrar) );
   generate_block();

   // Synthetic state in the shape of mainnet's largest types: per account one account object
   // (one key in owner and active, memo key), its statistics, a core and a second balance.
   const asset_id_type usd = create_user_issued_asset( "BENCHUSD" ).get_id();
   generate_block();
   const auto key = public_key_type( fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "k" ) ) )
                                        .get_public_key() );
   const auto start_fill = std::chrono::steady_clock::now();
   for( uint64_t i = 0; i < accounts; ++i )
   {
      const auto id = account_id_type( db.get_index_type<account_index>().get_next_id().instance() );
      const auto& stats = db.create<account_statistics_object>( [&]( account_statistics_object& s ) {
         s.owner = id;
         s.name = "bench-" + std::to_string( i );
         s.total_core_in_orders = 0;
      } );
      db.create<account_object>( [&]( account_object& a ) {
         a.name = stats.name;
         a.registrar = a.referrer = a.lifetime_referrer = registrar_id;
         a.network_fee_percentage = GRAPHENE_DEFAULT_NETWORK_PERCENT_OF_FEE;
         a.lifetime_referrer_fee_percentage = GRAPHENE_100_PERCENT - GRAPHENE_DEFAULT_NETWORK_PERCENT_OF_FEE;
         a.owner = authority( 1, key, 1 );
         a.active = authority( 1, key, 1 );
         a.options.memo_key = key;
         a.statistics = stats.get_id();
         a.creation_time = db.head_block_time();
         a.creation_block_num = db.head_block_num();
      } );
      db.create<account_balance_object>( [&]( account_balance_object& b ) {
         b.owner = id;
         b.asset_type = asset_id_type();
         b.balance = 0;   // same serialized size as any amount; keeps the supply checks intact
      } );
      db.create<account_balance_object>( [&]( account_balance_object& b ) {
         b.owner = id;
         b.asset_type = usd;
         b.balance = 0;
      } );
   }
   const double fill_s = std::chrono::duration<double>( std::chrono::steady_clock::now() - start_fill ).count();

   // Objects and serialized bytes per type, as the state hash sees them
   std::map<type_key, type_stats> per_type;
   uint64_t objects = 0;
   uint64_t bytes = 0;
   for( const uint8_t space : { uint8_t( protocol_ids ), uint8_t( implementation_ids ) } )
      for( uint32_t type = 0; type < 256; ++type )
      {
         const auto* idx = db.find_index( space, uint8_t( type ) );
         const bool excluded = ( space == protocol_ids && type == operation_history_object_type )
                            || ( space == implementation_ids && type == impl_transaction_history_object_type )
                            || ( space == implementation_ids && type == impl_account_history_object_type );
         if( idx == nullptr || excluded )   // PQ-C-1 section 1
            continue;
         idx->inspect_all_objects( [&]( const object& o ) {
            auto& t = per_type[ { space, uint8_t( type ) } ];
            const uint64_t n = o.pack().size() + 14;   // entry header: space, type, instance, size
            ++t.objects;
            t.bytes += n;
            ++objects;
            bytes += n;
         } );
      }

   // The hash itself: best of three runs
   double best = 1e9;
   fc::sha256 h;
   for( int run = 0; run < 3; ++run )
   {
      const auto t0 = std::chrono::steady_clock::now();
      h = db.compute_pq_state_hash();
      best = std::min( best, std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count() );
   }
   BOOST_CHECK( h == db.compute_pq_state_hash() );
   const double mb = double( bytes ) / 1e6;
   BOOST_TEST_MESSAGE( "synthetic state: " << objects << " objects, " << mb << " MB serialized ("
                       << accounts << " accounts added in " << fill_s << " s)" );
   BOOST_TEST_MESSAGE( "compute_pq_state_hash: " << best << " s = " << ( objects / best / 1e6 )
                       << " M objects/s = " << ( mb / best ) << " MB/s" );
   for( const auto& [k, t] : per_type )
      if( t.objects >= 100 )
         BOOST_TEST_MESSAGE( "  " << key_name( k ) << ": " << t.objects << " objects, "
                             << double( t.bytes ) / t.objects << " bytes each" );

   // Mainnet estimate: live objects per type times the measured size per type (the overall
   // average for types the synthetic state does not have), at the measured byte rate.
   const char* counts_file = std::getenv( "PQ_STATE_COUNTS" );
   if( counts_file == nullptr )
      return;
   std::ifstream in( counts_file );
   BOOST_REQUIRE( in );
   const double avg = double( bytes ) / objects;
   double est_objects = 0;
   double est_bytes = 0;
   std::string line;
   while( std::getline( in, line ) )
   {
      if( line.empty() || line[0] == '#' )
         continue;
      std::istringstream ls( line );
      std::string id;
      double count = 0;
      ls >> id >> count;
      const auto dot = id.find( '.' );
      const type_key k{ uint8_t( std::stoi( id.substr( 0, dot ) ) ), uint8_t( std::stoi( id.substr( dot + 1 ) ) ) };
      const auto itr = per_type.find( k );
      const double size = ( itr != per_type.end() && itr->second.objects > 0 )
                          ? double( itr->second.bytes ) / itr->second.objects : avg;
      est_objects += count;
      est_bytes += count * size;
   }
   const double rate = bytes / best;
   BOOST_TEST_MESSAGE( "mainnet estimate: " << est_objects << " objects, " << est_bytes / 1e6
                       << " MB serialized, hash time about " << est_bytes / rate << " s on this machine" );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
