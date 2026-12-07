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
 * Block size load test (plan section 7.4, BSIP PQ-A section 5): full blocks of transfers in
 * the transaction profiles of the plan, at several maximum block sizes. It measures what the
 * decision on the 2 -> 4 -> 8 MB steps and on MAX_MESSAGE_SIZE needs:
 *
 *   - signing cost of the transactions (wallet side, for reference)
 *   - mempool admission on the producing node (signature check and evaluation per transaction)
 *   - block production
 *   - on a second, independent node without plugins (a witness or seed node receiving the
 *     block): unpacking the received bytes, the parallel pre-verification
 *     (database::precompute_parallel) and push_block with full validation
 *   - the verification time of the same block on one core, for the plan's 1 s budget
 *   - block, signature and transaction sizes, memory (Linux), and an estimate of the block
 *     propagation time across several hops (each node validates before it relays)
 *
 * Profiles: ecdsa (v1 transfer, today's baseline), light (v2, ML-DSA-65 only) and dual (v2,
 * ML-DSA-65 + SLH-DSA, 2-of-2). Account authorities and the maximum block size are written
 * directly into both databases at the same head block: only the signature checks, the
 * evaluation and the block handling are measured, not the authority change rules.
 *
 * Settings (environment variables):
 *   PQ_LOAD_PROFILES     comma-separated profiles (default "ecdsa,light,dual")
 *   PQ_LOAD_BLOCK_SIZES  comma-separated maximum block sizes in KiB (default "2048,4096,8192")
 *   PQ_LOAD_BLOCKS       full blocks per profile and size (default 2)
 *   PQ_LOAD_ACCOUNTS     sending accounts, each with its own keys (default 16)
 *   PQ_LOAD_HASH_SCHEME  SLH-DSA parameter set of the dual profile: 128s or 128f (default 128s)
 *   PQ_LOAD_SIGN_THREADS threads that sign transactions (default: hardware threads)
 *   PQ_LOAD_BLOCK_INTERVAL  block interval in seconds for TPS, bandwidth, storage and the
 *                           propagation budget (default 3, as on mainnet; the test chain's own
 *                           interval does not affect the measured times)
 *   PQ_LOAD_BANDWIDTH_MBIT  link bandwidth per hop for the estimate (default 100)
 *   PQ_LOAD_LATENCY_MS      latency per hop for the estimate (default 100)
 *   PQ_LOAD_HOPS            hops from the producer to the farthest witness (default 4)
 *   PQ_LOAD_REPORT       optional path of a JSON report
 *
 * Run (Release build, on the reference witness hardware):
 *   tests/performance_test -t pq_block_load_tests --log_level=message
 * Quick check:
 *   PQ_LOAD_BLOCK_SIZES=256 PQ_LOAD_BLOCKS=1 PQ_LOAD_HASH_SCHEME=128f \
 *   tests/performance_test -t pq_block_load_tests --log_level=message
 */
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/protocol/transaction_v2.hpp>
#include <graphene/net/config.hpp>
#include <graphene/utilities/tempdir.hpp>

#include <fc/asio.hpp>
#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>
#include <fc/variant_object.hpp>

#include <database_fixture.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   using clock_type = std::chrono::steady_clock;

   double seconds_since( clock_type::time_point start )
   {
      return std::chrono::duration<double>( clock_type::now() - start ).count();
   }

   std::string env_str( const char* name, const std::string& fallback )
   {
      const char* v = std::getenv( name );
      return ( v != nullptr && *v != '\0' ) ? std::string( v ) : fallback;
   }

   uint64_t env_u64( const char* name, uint64_t fallback )
   {
      const char* v = std::getenv( name );
      return ( v != nullptr && *v != '\0' ) ? std::strtoull( v, nullptr, 10 ) : fallback;
   }

   std::vector<std::string> split( const std::string& s )
   {
      std::vector<std::string> out;
      std::stringstream ss( s );
      std::string item;
      while( std::getline( ss, item, ',' ) )
         if( !item.empty() )
            out.push_back( item );
      return out;
   }

   /// VmRSS and VmHWM in KiB (Linux; 0 elsewhere)
   std::pair<uint64_t, uint64_t> memory_kib()
   {
      std::ifstream status( "/proc/self/status" );
      std::string line;
      uint64_t rss = 0;
      uint64_t hwm = 0;
      while( std::getline( status, line ) )
      {
         if( line.rfind( "VmRSS:", 0 ) == 0 )
            rss = std::strtoull( line.c_str() + 6, nullptr, 10 );
         else if( line.rfind( "VmHWM:", 0 ) == 0 )
            hwm = std::strtoull( line.c_str() + 6, nullptr, 10 );
      }
      return { rss, hwm };
   }

   std::string cpu_model()
   {
      std::ifstream info( "/proc/cpuinfo" );
      std::string line;
      while( std::getline( info, line ) )
         if( line.rfind( "model name", 0 ) == 0 )
         {
            const auto pos = line.find( ':' );
            return pos == std::string::npos ? line : line.substr( pos + 2 );
         }
      return "unknown";
   }

   double median( std::vector<double> v )
   {
      if( v.empty() )
         return 0;
      std::sort( v.begin(), v.end() );
      const size_t n = v.size();
      return n % 2 == 1 ? v[n / 2] : ( v[n / 2 - 1] + v[n / 2] ) / 2;
   }

   /// fixed-point text with @p digits decimals (also used in the JSON report: fc writes doubles
   /// as strings with 17 digits)
   std::string fmt( double v, int digits = 3 )
   {
      std::ostringstream out;
      out << std::fixed << std::setprecision( digits ) << v;
      return out.str();
   }

   double max_of( const std::vector<double>& v )
   {
      return v.empty() ? 0 : *std::max_element( v.begin(), v.end() );
   }

   enum class profile_type { ecdsa, light, dual };

   profile_type parse_profile( const std::string& name )
   {
      if( name == "ecdsa" ) return profile_type::ecdsa;
      if( name == "light" ) return profile_type::light;
      if( name == "dual" )  return profile_type::dual;
      FC_THROW( "unknown profile ${p} (use ecdsa, light or dual)", ("p", name) );
   }

   /// Measurements of one full block
   struct block_sample
   {
      uint64_t transactions = 0;
      uint64_t block_bytes = 0;       ///< packed block, including the v2 signature sidecar
      uint64_t signature_bytes = 0;   ///< v1 signatures or v2 sidecar entries
      double sign_wall = 0;           ///< signing all transactions, PQ_LOAD_SIGN_THREADS threads
      double sign_cpu = 0;            ///< sum of the per-transaction signing times
      double admit = 0;               ///< precompute + push_transaction on the producer
      double produce = 0;             ///< generate_block on the producer
      double unpack = 0;              ///< receiver: bytes -> signed_block
      double precompute = 0;          ///< receiver: precompute_parallel
      double push = 0;                ///< receiver: push_block (full validation)
      double verify_one_core = 0;     ///< signature verification of the block on one core
   };

   struct load_fixture : database_fixture
   {
      fc::temp_directory receiver_dir{ graphene::utilities::temp_directory_path() };
      std::unique_ptr<database> receiver;   ///< second node, no plugins

      struct sender
      {
         account_id_type        id;
         fc::ecc::private_key   ecdsa;
         fc::pq::private_key    lattice;
         fc::pq::private_key    hash;
      };
      std::vector<sender> senders;
      uint64_t transfer_counter = 0;   ///< makes every transaction unique

      ~load_fixture()
      {
         if( receiver )
            receiver->close();
      }

      /// Opens the receiver with the fixture's genesis and replays the chain so far.
      void open_receiver()
      {
         receiver = std::make_unique<database>();
         genesis_state_type genesis = genesis_state;
         genesis.initial_chain_id = db.get_chain_id();
         receiver->open( receiver_dir.path(), [&genesis]() { return genesis; }, "TEST" );
         BOOST_REQUIRE( receiver->get_chain_id() == db.get_chain_id() );
         sync_receiver();
      }

      /// Pushes the producer's blocks the receiver does not have yet (setup, not measured).
      void sync_receiver()
      {
         while( receiver->head_block_num() < db.head_block_num() )
         {
            auto b = db.fetch_block_by_number( receiver->head_block_num() + 1 );
            BOOST_REQUIRE( b.valid() );
            receiver->push_block( *b, database::skip_witness_signature | database::skip_transaction_signatures
                                      | database::skip_merkle_check );
         }
         BOOST_REQUIRE( receiver->head_block_id() == db.head_block_id() );
      }

      /// The same direct change on both nodes, at the same head block, with no pending transactions.
      template<typename F>
      void on_both( F&& change )
      {
         sync_receiver();
         change( db );
         change( *receiver );
      }

      signed_block produce( uint32_t skip )
      {
         return db.generate_block( db.get_slot_time( 1 ), db.get_scheduled_witness( 1 ), init_account_priv_key, skip );
      }

      void create_senders( uint64_t count, fc::pq::scheme hash_scheme )
      {
         for( uint64_t i = 0; i < count; ++i )
         {
            const std::string name = "load" + std::to_string( i );
            const auto ecdsa = generate_private_key( name );
            set_expiration( db, trx );   // the fixture's helpers reuse trx
            const account_object& acct = create_account( name, ecdsa.get_public_key() );
            transfer( committee_account, acct.get_id(), asset( 10000000000LL ) );
            senders.push_back( { acct.get_id(), ecdsa,
                  fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_65, fc::sha256::hash( name + "-l" ) ),
                  fc::pq::private_key::from_seed( hash_scheme, fc::sha256::hash( name + "-h" ) ) } );
         }
         generate_block();
      }

      /// Gives every sender the authorities of @p p (owner stays dual-family for the PQ profiles,
      /// as the light profile requires).
      void set_authorities( profile_type p )
      {
         on_both( [this,p]( database& d ) {
            for( const auto& s : senders )
               d.modify( s.id( d ), [&s,p]( account_object& a ) {
                  const public_key_type l = pq_commitment_key( s.lattice.get_public_key() );
                  const public_key_type h = pq_commitment_key( s.hash.get_public_key() );
                  switch( p )
                  {
                  case profile_type::ecdsa:
                     a.active = authority( 1, public_key_type( s.ecdsa.get_public_key() ), 1 );
                     a.owner = a.active;
                     break;
                  case profile_type::light:
                     a.active = authority( 1, l, 1 );
                     a.owner = authority( 2, l, 1, h, 1 );
                     break;
                  case profile_type::dual:
                     a.active = authority( 2, l, 1, h, 1 );
                     a.owner = a.active;
                     break;
                  }
               } );
         } );
      }

      void set_maximum_block_size( uint32_t bytes )
      {
         on_both( [bytes]( database& d ) {
            d.modify( d.get_global_properties(), [bytes]( global_property_object& gpo ) {
               gpo.parameters.maximum_block_size = bytes;
            } );
         } );
      }

      /// An unsigned transfer from sender @p i (unique through transfer_counter).
      transaction make_transfer( size_t i, fc::time_point_sec expiration )
      {
         transaction t;
         t.operations.emplace_back( transfer_operation() );
         auto& op = t.operations.back().get<transfer_operation>();
         op.from = senders[i % senders.size()].id;
         op.to = senders[( i + 1 ) % senders.size()].id;
         op.amount = asset( int64_t( 1 + ( ++transfer_counter ) ) );
         t.expiration = expiration;
         return t;
      }

      /// Signs the transactions in parallel; returns the in-node form, in order.
      std::vector<signed_transaction> sign_all( const std::vector<transaction>& unsigned_trxs, profile_type p,
                                                uint64_t threads, double& wall, double& cpu )
      {
         std::vector<signed_transaction> out( unsigned_trxs.size() );
         std::vector<double> cost( unsigned_trxs.size(), 0 );
         const chain_id_type chain_id = db.get_chain_id();
         std::atomic<size_t> next{ 0 };
         auto worker = [&]() {
            for( size_t i = next++; i < unsigned_trxs.size(); i = next++ )
            {
               const auto start = clock_type::now();
               const sender& s = senders[i % senders.size()];
               if( p == profile_type::ecdsa )
               {
                  signed_transaction st( unsigned_trxs[i] );
                  st.sign( s.ecdsa, chain_id );
                  out[i] = std::move( st );
               }
               else
               {
                  signed_transaction_v2 v2( unsigned_trxs[i] );
                  v2.sign( s.lattice, chain_id );
                  if( p == profile_type::dual )
                     v2.sign( s.hash, chain_id );
                  out[i] = v2.to_signed_transaction();
               }
               cost[i] = seconds_since( start );
            }
         };
         const auto start = clock_type::now();
         std::vector<std::thread> pool;
         for( uint64_t t = 1; t < threads; ++t )
            pool.emplace_back( worker );
         worker();
         for( auto& t : pool )
            t.join();
         wall = seconds_since( start );
         cpu = 0;
         for( double c : cost )
            cpu += c;
         return out;
      }

      /// Size a transaction adds to a block, as database::_generate_block() counts it
      static uint64_t block_cost( const signed_transaction& t )
      {
         uint64_t size = fc::raw::pack_size( t );
         if( !t.v2_signatures.empty() )
            size += fc::raw::pack_size( trx_v2_signatures{ 0, t.v2_signatures } );
         return size;
      }

      /// Verifies all signatures of @p block on this thread (fresh copy, no cached keys).
      double verify_on_one_core( const std::vector<char>& packed )
      {
         const signed_block block = fc::raw::unpack<signed_block>( packed );
         std::vector<const vector<any_signature>*> v2( block.transactions.size(), nullptr );
         if( block.has_v2_signatures() )
            for( const auto& entry : *block.extensions.value.v2_signatures )
               v2[ entry.trx_in_block ] = &entry.signatures;
         const chain_id_type chain_id = db.get_chain_id();
         const auto start = clock_type::now();
         for( size_t i = 0; i < block.transactions.size(); ++i )
         {
            if( v2[i] != nullptr )
               block.transactions[i].precompute_v2_signature_keys( *v2[i], chain_id );
            else
               block.transactions[i].get_signature_keys( chain_id );
         }
         return seconds_since( start );
      }

      /// Fills, produces and validates one block of profile @p p; the maximum block size is set.
      block_sample run_block( profile_type p, uint32_t max_block_size, uint64_t sign_threads )
      {
         block_sample s;
         const auto& params = db.get_global_properties().parameters;
         const fc::time_point_sec expiration = db.head_block_time() + fc::seconds( 3600 );

         // How many transactions fit: one sample gives the size, the block header and a margin
         // for size differences between transactions are kept free.
         double unused_wall = 0;
         double unused_cpu = 0;
         const uint64_t sample_cost =
               block_cost( sign_all( { make_transfer( 0, expiration ) }, p, 1, unused_wall, unused_cpu ).front() );
         const uint64_t budget = max_block_size - 1024;
         const uint64_t count = budget / ( sample_cost + 16 );
         BOOST_REQUIRE_GT( count, 0u );

         std::vector<transaction> unsigned_trxs;
         unsigned_trxs.reserve( count );
         for( uint64_t i = 0; i < count; ++i )
            unsigned_trxs.push_back( make_transfer( i, expiration ) );
         const auto signed_trxs = sign_all( unsigned_trxs, p, sign_threads, s.sign_wall, s.sign_cpu );

         // mempool admission, as application::handle_transaction() does it
         {
            const auto start = clock_type::now();
            for( const auto& st : signed_trxs )
            {
               precomputable_transaction ptx( st );
               db.precompute_parallel( ptx ).wait();
               db.push_transaction( ptx, database::skip_nothing );
            }
            s.admit = seconds_since( start );
         }

         signed_block block;
         {
            const auto start = clock_type::now();
            block = produce( database::skip_nothing );
            s.produce = seconds_since( start );
         }
         BOOST_REQUIRE_EQUAL( block.transactions.size(), signed_trxs.size() );   // the block took them all
         s.transactions = block.transactions.size();

         const std::vector<char> packed = fc::raw::pack( block );
         s.block_bytes = packed.size();
         BOOST_REQUIRE_LE( s.block_bytes, params.maximum_block_size );
         if( block.has_v2_signatures() )
            s.signature_bytes = fc::raw::pack_size( *block.extensions.value.v2_signatures );
         else
            for( const auto& t : block.transactions )
               s.signature_bytes += fc::raw::pack_size( t.signatures );

         s.verify_one_core = verify_on_one_core( packed );

         // the receiving node, as application::handle_block() does it
         {
            auto start = clock_type::now();
            const signed_block received = fc::raw::unpack<signed_block>( packed );
            s.unpack = seconds_since( start );

            start = clock_type::now();
            receiver->precompute_parallel( received, database::skip_nothing ).wait();
            s.precompute = seconds_since( start );

            start = clock_type::now();
            receiver->push_block( received, database::skip_nothing );
            s.push = seconds_since( start );
         }
         BOOST_REQUIRE( receiver->head_block_id() == db.head_block_id() );
         return s;
      }
   };

} // anonymous namespace

BOOST_FIXTURE_TEST_SUITE( pq_block_load_tests, load_fixture )

BOOST_AUTO_TEST_CASE( pq_block_load_test )
{ try {
   const auto profile_names = split( env_str( "PQ_LOAD_PROFILES", "ecdsa,light,dual" ) );
   const auto size_names = split( env_str( "PQ_LOAD_BLOCK_SIZES", "2048,4096,8192" ) );
   const uint64_t blocks = std::max<uint64_t>( 1, env_u64( "PQ_LOAD_BLOCKS", 2 ) );
   const uint64_t accounts = std::max<uint64_t>( 2, env_u64( "PQ_LOAD_ACCOUNTS", 16 ) );
   const std::string hash_name = env_str( "PQ_LOAD_HASH_SCHEME", "128s" );
   const uint64_t sign_threads = std::max<uint64_t>( 1, env_u64( "PQ_LOAD_SIGN_THREADS",
                                                                 std::max( 1u, std::thread::hardware_concurrency() ) ) );
   const double bandwidth_bit = double( env_u64( "PQ_LOAD_BANDWIDTH_MBIT", 100 ) ) * 1e6;
   const double latency = double( env_u64( "PQ_LOAD_LATENCY_MS", 100 ) ) / 1000;
   const uint64_t hops = std::max<uint64_t>( 1, env_u64( "PQ_LOAD_HOPS", 4 ) );
   const uint32_t block_interval = uint32_t( std::max<uint64_t>( 1, env_u64( "PQ_LOAD_BLOCK_INTERVAL", 3 ) ) );
   const std::string report_path = env_str( "PQ_LOAD_REPORT", "" );

   FC_ASSERT( hash_name == "128s" || hash_name == "128f", "PQ_LOAD_HASH_SCHEME is 128s or 128f" );
   const fc::pq::scheme hash_scheme = hash_name == "128s" ? fc::pq::scheme::slh_dsa_sha2_128s
                                                          : fc::pq::scheme::slh_dsa_sha2_128f;
   std::vector<profile_type> profiles;
   for( const auto& n : profile_names )
      profiles.push_back( parse_profile( n ) );
   std::vector<uint32_t> sizes;
   for( const auto& n : size_names )
   {
      const uint64_t kib = std::strtoull( n.c_str(), nullptr, 10 );
      FC_ASSERT( kib >= 16 && kib <= 64 * 1024, "block sizes are 16 KiB to 64 MiB" );
      sizes.push_back( uint32_t( kib * 1024 ) );
   }

   // v2 transactions need HF-PQ1; HF-PQ2 must not have passed (ECDSA still valid for the baseline)
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();
   BOOST_REQUIRE( db.head_block_time() < HARDFORK_PQ2_TIME );
   create_senders( accounts, hash_scheme );
   open_receiver();

   const uint32_t precompute_threads = fc::asio::default_io_service_scope::get_num_threads();
   const double blocks_per_year = 365.0 * 24 * 3600 / block_interval;

   BOOST_TEST_MESSAGE( "PQ block load test: CPU " << cpu_model() << ", " << std::thread::hardware_concurrency()
                       << " hardware threads, " << precompute_threads << " precompute threads, " << sign_threads
                       << " signing threads, SLH-DSA-SHA2-" << hash_name << ", " << hops << " hops at "
                       << fmt( bandwidth_bit / 1e6, 0 ) << " Mbit/s and " << fmt( latency * 1000, 0 ) << " ms per hop"
                       << ", P2P MAX_MESSAGE_SIZE " << MAX_MESSAGE_SIZE << " bytes" );
#ifndef NDEBUG
   BOOST_TEST_MESSAGE( "WARNING: debug build; the timings are not representative" );
#endif

   fc::variants results;
   for( size_t pi = 0; pi < profiles.size(); ++pi )
   {
      set_authorities( profiles[pi] );
      for( uint32_t size : sizes )
      {
         set_maximum_block_size( size );
         std::vector<block_sample> samples;
         for( uint64_t b = 0; b < blocks; ++b )
            samples.push_back( run_block( profiles[pi], size, sign_threads ) );

         auto collect = [&samples]( double block_sample::* field ) {
            std::vector<double> v;
            for( const auto& s : samples )
               v.push_back( s.*field );
            return v;
         };
         const auto& last = samples.back();
         const double trx = double( last.transactions );
         const double tps = trx / block_interval;
         const double receive = median( collect( &block_sample::unpack ) ) + median( collect( &block_sample::precompute ) )
                                + median( collect( &block_sample::push ) );
         const double transfer_time = double( last.block_bytes ) * 8 / bandwidth_bit;
         const double propagation = double( hops ) * ( latency + transfer_time + receive );
         const double verify_one_core = median( collect( &block_sample::verify_one_core ) );
         const auto mem = memory_kib();
         const bool fits_p2p = last.block_bytes + 64 <= MAX_MESSAGE_SIZE;

         const double admit = median( collect( &block_sample::admit ) );
         BOOST_TEST_MESSAGE( "\n== " << profile_names[pi] << ", maximum block size " << size / 1024 << " KiB" );
         BOOST_TEST_MESSAGE( "   transactions/block " << last.transactions << " (" << fmt( tps, 1 ) << " TPS at "
                             << block_interval << " s), block " << last.block_bytes << " bytes, signatures "
                             << last.signature_bytes << " bytes (" << fmt( 100.0 * last.signature_bytes / last.block_bytes, 1 )
                             << " %), " << last.block_bytes / std::max<uint64_t>( 1, last.transactions ) << " bytes/trx" );
         BOOST_TEST_MESSAGE( "   signing:      " << fmt( 1000 * median( collect( &block_sample::sign_cpu ) ) / trx, 2 )
                             << " ms/trx on one core; " << fmt( median( collect( &block_sample::sign_wall ) ) )
                             << " s per block with " << sign_threads << " threads" );
         BOOST_TEST_MESSAGE( "   producer:     admission " << fmt( admit ) << " s (" << fmt( trx / std::max( 1e-9, admit ), 0 )
                             << " trx/s), block production " << fmt( median( collect( &block_sample::produce ) ) ) << " s" );
         BOOST_TEST_MESSAGE( "   receiver:     unpack " << fmt( median( collect( &block_sample::unpack ) ) )
                             << " s, precompute " << fmt( median( collect( &block_sample::precompute ) ) )
                             << " s, push_block " << fmt( median( collect( &block_sample::push ) ) ) << " s (max "
                             << fmt( max_of( collect( &block_sample::push ) ) ) << " s), total " << fmt( receive ) << " s" );
         BOOST_TEST_MESSAGE( "   verification: " << fmt( verify_one_core ) << " s on one core (plan budget 1 s: "
                             << ( verify_one_core <= 1.0 ? "met" : "EXCEEDED" ) << ")" );
         BOOST_TEST_MESSAGE( "   propagation:  " << fmt( propagation ) << " s over " << hops << " hops ("
                             << fmt( 100.0 * propagation / block_interval, 1 ) << " % of the block interval)" );
         BOOST_TEST_MESSAGE( "   load:         " << fmt( 8.0 * last.block_bytes / block_interval / 1e6, 2 )
                             << " Mbit/s per peer, " << fmt( double( last.block_bytes ) * blocks_per_year / 1e12, 2 )
                             << " TB/year, of which signatures " << fmt( double( last.signature_bytes ) * blocks_per_year / 1e12, 2 )
                             << " TB/year (in the block header, not prunable: BSIP PQ-A section 5)" );
         BOOST_TEST_MESSAGE( "   memory:       RSS " << mem.first / 1024 << " MiB, peak " << mem.second / 1024 << " MiB"
                             << ( fits_p2p ? "" : "; the block does NOT fit the current P2P MAX_MESSAGE_SIZE" ) );

         fc::mutable_variant_object r;
         r( "profile", profile_names[pi] )
          ( "maximum_block_size", uint64_t( size ) )
          ( "blocks", uint64_t( samples.size() ) )
          ( "transactions_per_block", last.transactions )
          ( "tps", fmt( tps, 4 ) )
          ( "block_bytes", last.block_bytes )
          ( "signature_bytes", last.signature_bytes )
          ( "sign_ms_per_trx_one_core", fmt( 1000 * median( collect( &block_sample::sign_cpu ) ) / trx, 4 ) )
          ( "sign_block_wall_s", fmt( median( collect( &block_sample::sign_wall ) ), 4 ) )
          ( "admission_s", fmt( admit, 4 ) )
          ( "production_s", fmt( median( collect( &block_sample::produce ) ), 4 ) )
          ( "receiver_unpack_s", fmt( median( collect( &block_sample::unpack ) ), 4 ) )
          ( "receiver_precompute_s", fmt( median( collect( &block_sample::precompute ) ), 4 ) )
          ( "receiver_push_block_s", fmt( median( collect( &block_sample::push ) ), 4 ) )
          ( "receiver_push_block_max_s", fmt( max_of( collect( &block_sample::push ) ), 4 ) )
          ( "receiver_total_s", fmt( receive, 4 ) )
          ( "verify_one_core_s", fmt( verify_one_core, 4 ) )
          ( "propagation_estimate_s", fmt( propagation, 4 ) )
          ( "fits_p2p_max_message_size", fits_p2p )
          ( "rss_kib", mem.first )
          ( "peak_rss_kib", mem.second );
         results.emplace_back( r );
      }
   }

   if( !report_path.empty() )
   {
      fc::mutable_variant_object setup;
      setup( "cpu", cpu_model() )
           ( "hardware_threads", uint64_t( std::thread::hardware_concurrency() ) )
           ( "precompute_threads", uint64_t( precompute_threads ) )
           ( "sign_threads", sign_threads )
           ( "block_interval_s", uint64_t( block_interval ) )
           ( "hash_scheme", "SLH-DSA-SHA2-" + hash_name )
           ( "accounts", accounts )
           ( "bandwidth_mbit", fmt( bandwidth_bit / 1e6, 1 ) )
           ( "latency_ms", fmt( latency * 1000, 1 ) )
           ( "hops", hops )
           ( "p2p_max_message_size", uint64_t( MAX_MESSAGE_SIZE ) )
#ifdef NDEBUG
           ( "build", "release" );
#else
           ( "build", "debug" );
#endif
      fc::mutable_variant_object report;
      report( "setup", setup )( "results", results );
      std::ofstream out( report_path );
      out << fc::json::to_pretty_string( fc::variant( report, 10 ) ) << "\n";
      BOOST_TEST_MESSAGE( "report written to " << report_path );
   }
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
