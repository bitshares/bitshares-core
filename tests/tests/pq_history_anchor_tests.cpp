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


#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/witness_object.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include <cstring>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

// BSIP PQ-C section 6: the history anchor

namespace {

   const fc::pq::private_key wl = fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_65,
                                                                  fc::sha256::hash( std::string( "anchor-l" ) ) );
   const public_key_type wl_c = pq_commitment_key( wl.get_public_key() );

   /// The first 20 bytes of SHA-256("block-i"), as in the reference script
   block_id_type test_id( uint32_t i )
   {
      const auto h = fc::sha256::hash( std::string( "block-" ) + std::to_string( i ) );
      block_id_type id;
      memcpy( id._hash, h.data(), sizeof( id._hash ) );
      return id;
   }

   signed_block fresh( const signed_block& b )   // drops the cached id and signee
   {
      return fc::raw::unpack<signed_block>( fc::raw::pack( b ) );
   }

   struct anchor_fixture : database_fixture
   {
      vector<block_id_type> chain_ids()
      {
         vector<block_id_type> ids;
         for( uint32_t n = 1; n <= db.head_block_num(); ++n )
            ids.push_back( db.fetch_block_by_number( n )->id() );
         return ids;
      }

      signed_block produce()
      {
         return db.generate_block( db.get_slot_time( 1 ), db.get_scheduled_witness( 1 ), init_account_priv_key,
                                   { wl }, database::skip_nothing );
      }

      /// Re-signs @p b (post-quantum key of the fixture, then ECDSA) after a header change
      signed_block resign( signed_block b )
      {
         b.sign_pq( { wl } );
         b.sign( init_account_priv_key );
         return fresh( b );
      }
   };
}

BOOST_FIXTURE_TEST_SUITE( pq_history_anchor_tests, anchor_fixture )

BOOST_AUTO_TEST_CASE( history_tree_matches_reference )
{ try {
   // Roots from an independent implementation (Python hashlib.sha3_256, level by level)
   const std::map<uint32_t, std::string> expected = {
      { 1,  "748aca7dddc50e670b87592d4e1640273a8cd3e8715806381bec4efb70d9166d" },
      { 2,  "47e59aa7bf3cfc4cfd039142c402efdd1be540398914f0199789538604c2d08f" },
      { 3,  "c9a1bc233f69af276a6c705bccef79515dcb44d1dfa09cd6fd55625748cc4ea7" },
      { 5,  "0c00eb39f72755ee7430e33597ee562924e57a0d44826419845dbe2f80fd68d1" },
      { 7,  "eb93ec3126a65b946b4550e948eccb5eb4f11f4866db938f04ac6ed27f2e4786" },
      { 8,  "ca250bf6e5e425ad0d51c18640e41e5ea3bd44d0295c73db506b8851842351d0" },
      { 13, "09df17cdd709e236cdd7675f5f13ae00315bdef33c7fdce3d360e2cee35ff929" } };
   BOOST_CHECK_EQUAL( test_id( 1 ).str(), "89a1a98e709fa672374b463bbd8d5946ff4f530c" );

   BOOST_CHECK( pq_history_root( {} ) == fc::sha256() );
   BOOST_CHECK( pq_history_root_of( {} ) == fc::sha256() );

   vector<block_id_type> ids;
   vector<fc::sha256> frontier;
   for( uint32_t n = 1; n <= 70; ++n )
   {
      pq_history_append( frontier, n - 1, pq_history_leaf( test_id( n ) ) );
      ids.push_back( test_id( n ) );
      // one subtree per set bit of n
      uint32_t bits = 0;
      for( uint32_t k = n; k != 0; k >>= 1 )
         bits += k & 1;
      BOOST_CHECK_EQUAL( frontier.size(), bits );
      // the incremental form equals the level-by-level construction
      BOOST_CHECK( pq_history_root( frontier ) == pq_history_root_of( ids ) );
      const auto itr = expected.find( n );
      if( itr != expected.end() )
         BOOST_CHECK_EQUAL( pq_history_root_of( ids ).str(), itr->second );
   }
   // order matters
   std::swap( ids[0], ids[1] );
   BOOST_CHECK( pq_history_root_of( ids ) != pq_history_root( frontier ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( anchor_in_first_pq_signed_block )
{ try {
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();
   generate_blocks( 5 );

   // no witness has post-quantum keys yet: no anchor, the tree keeps growing
   {
      const auto& dgp = db.get_dynamic_global_properties();
      BOOST_CHECK( !dgp.pq_v1_history_root.valid() );
      BOOST_CHECK( pq_history_root( dgp.pq_history_frontier ) == pq_history_root_of( chain_ids() ) );
      BOOST_CHECK( !db.fetch_block_by_number( db.head_block_num() )->extensions.value.history_anchor.valid() );
   }

   // the next producer gets a post-quantum key: its block is the anchor block
   const witness_id_type w = db.get_scheduled_witness( 1 );
   db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys = { wl_c }; } );
   const fc::sha256 expected_root = pq_history_root_of( chain_ids() );
   const signed_block good = produce();
   BOOST_REQUIRE( good.extensions.value.history_anchor.valid() );
   BOOST_CHECK( good.extensions.value.history_anchor->v1_history_root == expected_root );
   BOOST_REQUIRE( db.get_dynamic_global_properties().pq_v1_history_root.valid() );
   BOOST_CHECK( *db.get_dynamic_global_properties().pq_v1_history_root == expected_root );
   BOOST_CHECK( db.get_dynamic_global_properties().pq_history_frontier.empty() );

   // JSON and binary round trips keep the anchor
   const auto json_copy = fc::json::from_string( fc::json::to_string( good ) ).as<signed_block>( 200 );
   BOOST_CHECK( json_copy.id() == good.id() );
   BOOST_CHECK( fresh( good ).id() == good.id() );

   // replace the anchor block with invalid variants
   db.pop_block();
   db.clear_pending();
   const auto skip = database::skip_nothing;
   {
      auto b = good;
      b.extensions.value.history_anchor.reset();                 // missing
      BOOST_CHECK_THROW( PUSH_BLOCK( db, resign( b ), skip ), fc::exception );
   }
   {
      auto b = good;
      b.extensions.value.history_anchor->v1_history_root = fc::sha256::hash( std::string( "forged" ) );
      BOOST_CHECK_THROW( PUSH_BLOCK( db, resign( b ), skip ), fc::exception );
   }
   {
      auto b = good;
      b.extensions.value.history_anchor->extensions.insert( void_t() );   // state_hash not defined yet
      BOOST_CHECK_THROW( PUSH_BLOCK( db, resign( b ), skip ), fc::exception );
   }
   PUSH_BLOCK( db, good, skip );
   BOOST_CHECK( db.get_dynamic_global_properties().pq_v1_history_root.valid() );

   // later blocks carry no anchor, even from witnesses with post-quantum keys
   generate_block();
   BOOST_CHECK( !db.fetch_block_by_number( db.head_block_num() )->extensions.value.history_anchor.valid() );
   const witness_id_type w2 = db.get_scheduled_witness( 1 );
   db.modify( w2( db ), []( witness_object& o ) { o.pq_signing_keys = { wl_c }; } );
   const signed_block next = produce();
   BOOST_CHECK( !next.extensions.value.history_anchor.valid() );
   db.pop_block();
   db.clear_pending();
   {
      auto b = next;
      pq_history_anchor a;
      a.v1_history_root = expected_root;
      b.extensions.value.history_anchor = a;
      BOOST_CHECK_THROW( PUSH_BLOCK( db, resign( b ), skip ), fc::exception );
   }
   PUSH_BLOCK( db, next, skip );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( no_anchor_before_hardfork )
{ try {
   // a witness with post-quantum keys before HF-PQ1 produces no anchor; one is rejected
   generate_block();
   const witness_id_type w = db.get_scheduled_witness( 1 );
   db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys = { wl_c }; } );
   const signed_block b = db.generate_block( db.get_slot_time( 1 ), w, init_account_priv_key, database::skip_nothing );
   BOOST_CHECK( !b.extensions.value.history_anchor.valid() );
   db.pop_block();
   db.clear_pending();
   auto bad = b;
   pq_history_anchor a;
   a.v1_history_root = pq_history_root_of( chain_ids() );
   bad.extensions.value.history_anchor = a;
   bad.sign( init_account_priv_key );
   BOOST_CHECK_THROW( PUSH_BLOCK( db, fresh( bad ), database::skip_nothing ), fc::exception );
   PUSH_BLOCK( db, b, database::skip_nothing );
   BOOST_CHECK( pq_history_root( db.get_dynamic_global_properties().pq_history_frontier )
                == pq_history_root_of( chain_ids() ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
