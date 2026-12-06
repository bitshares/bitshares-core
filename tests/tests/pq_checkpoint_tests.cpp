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

#include <graphene/app/pq_release.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/protocol/pq_checkpoints.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

// BSIP PQ-C section 6: signed release checkpoints

namespace {

   fc::pq::private_key release_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( "release-" + label ) );
   }
   const fc::pq::private_key lattice_a = release_key( fc::pq::scheme::ml_dsa_65, "a" );
   const fc::pq::private_key lattice_b = release_key( fc::pq::scheme::ml_dsa_65, "b" );
   const fc::pq::private_key hash_h = release_key( fc::pq::scheme::slh_dsa_sha2_128f, "h" );

   public_key_type commitment( const fc::pq::private_key& k ) { return pq_commitment_key( k.get_public_key() ); }

   flat_set<public_key_type> release_keys()
   {
      return { commitment( lattice_a ), commitment( lattice_b ), commitment( hash_h ) };
   }

   pq_release_checkpoints make_set( const chain_id_type& chain, const flat_map<uint32_t, fc::sha256>& cps,
                                    const vector<fc::pq::private_key>& signers )
   {
      pq_release_checkpoints set;
      set.chain_id = chain;
      set.release = "test-1";
      set.checkpoints = cps;
      set.sign( signers );
      return set;
   }
}

BOOST_FIXTURE_TEST_SUITE( pq_checkpoint_tests, database_fixture )

BOOST_AUTO_TEST_CASE( signatures_and_threshold )
{ try {
   const chain_id_type chain = db.get_chain_id();
   const flat_map<uint32_t, fc::sha256> cps{ { 10, fc::sha256::hash( std::string( "b10" ) ) } };
   const auto keys = release_keys();

   // one signature of each family
   const auto good = make_set( chain, cps, { lattice_a, hash_h } );
   good.verify( chain, keys, 2 );
   // JSON and binary round trips keep the set valid
   fc::json::from_string( fc::json::to_string( good ) ).as<pq_release_checkpoints>( 10 ).verify( chain, keys, 2 );
   fc::raw::unpack<pq_release_checkpoints>( fc::raw::pack( good ) ).verify( chain, keys, 2 );

   BOOST_CHECK_THROW( good.verify( chain, keys, 3 ), fc::exception );               // too few
   BOOST_CHECK_THROW( good.verify( chain, keys, 1 ), fc::exception );               // threshold below 2
   BOOST_CHECK_THROW( good.verify( chain, {}, 2 ), fc::exception );                 // no keys
   BOOST_CHECK_THROW( good.verify( fc::sha256::hash( std::string( "other" ) ), keys, 2 ), fc::exception );
   BOOST_CHECK_THROW( make_set( chain, cps, { lattice_a, lattice_b } ).verify( chain, keys, 2 ),
                      fc::exception );                                               // one family only
   BOOST_CHECK_THROW( make_set( chain, cps, { lattice_a, lattice_a, hash_h } ).verify( chain, keys, 3 ),
                      fc::exception );                                               // same key twice
   make_set( chain, cps, { lattice_a, lattice_b, hash_h } ).verify( chain, keys, 3 );

   const auto stranger = release_key( fc::pq::scheme::ml_dsa_65, "stranger" );
   BOOST_CHECK_THROW( make_set( chain, cps, { stranger, hash_h } ).verify( chain, keys, 2 ), fc::exception );
   {
      auto tampered = good;                                                          // changed after signing
      tampered.checkpoints[11] = fc::sha256::hash( std::string( "b11" ) );
      BOOST_CHECK_THROW( tampered.verify( chain, keys, 2 ), fc::exception );
   }
   {
      auto tampered = good;
      tampered.release = "test-2";
      BOOST_CHECK_THROW( tampered.verify( chain, keys, 2 ), fc::exception );
   }
   {
      auto ext = good;
      ext.extensions.insert( void_t() );
      BOOST_CHECK_THROW( ext.verify( chain, keys, 2 ), fc::exception );
   }
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( blocks_must_match_checkpoints )
{ try {
   generate_blocks( 5 );
   const uint32_t n = db.head_block_num();
   const signed_block stored = *db.fetch_block_by_number( n );
   const fc::sha256 id = pq_block_id_v2( stored );
   // the v2 id is canonical: the same after a JSON round trip, different for another block
   BOOST_CHECK( pq_block_id_v2( fc::json::from_string( fc::json::to_string( stored ) ).as<signed_block>( 200 ) ) == id );
   BOOST_CHECK( pq_block_id_v2( *db.fetch_block_by_number( n - 1 ) ) != id );

   // a set that does not verify stops the node; a set for another chain is ignored
   BOOST_CHECK_THROW( db.add_pq_release_checkpoints( { make_set( db.get_chain_id(), { { n, id } }, { lattice_a } ) },
                                                     release_keys(), 2 ), fc::exception );
   db.add_pq_release_checkpoints( { make_set( fc::sha256::hash( std::string( "other" ) ), { { n + 1, id } },
                                              { lattice_a } ) }, release_keys(), 2 );
   BOOST_CHECK( db.get_pq_checkpoints().empty() );

   // the stored block matches its checkpoint and is accepted again
   db.pop_block();
   db.clear_pending();
   db.add_pq_release_checkpoints( { make_set( db.get_chain_id(), { { n, id } }, { lattice_a, hash_h } ) },
                                  release_keys(), 2 );
   BOOST_REQUIRE_EQUAL( db.get_pq_checkpoints().size(), 1u );
   PUSH_BLOCK( db, stored, database::skip_witness_signature );   // the fixture does not sign blocks
   BOOST_CHECK_EQUAL( db.head_block_num(), n );

   // a conflicting set is rejected
   BOOST_CHECK_THROW( db.add_pq_release_checkpoints( { make_set( db.get_chain_id(),
                         { { n, fc::sha256::hash( std::string( "x" ) ) } }, { lattice_a, hash_h } ) },
                      release_keys(), 2 ), fc::exception );

   // any other block at a checkpoint height is rejected
   db.add_pq_release_checkpoints( { make_set( db.get_chain_id(), { { n + 1, fc::sha256::hash( std::string( "x" ) ) } },
                                              { lattice_b, hash_h } ) }, release_keys(), 2 );
   BOOST_CHECK_THROW( generate_block(), fc::exception );
   BOOST_CHECK_EQUAL( db.head_block_num(), n );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( release_configuration )
{ try {
   // nothing is compiled in until release keys exist
   const auto embedded = graphene::app::embedded_pq_release_config();
   BOOST_CHECK( embedded.keys.empty() );
   BOOST_CHECK( embedded.sets.empty() );
   BOOST_CHECK_EQUAL( embedded.threshold, pq_release_min_threshold );

   graphene::app::pq_release_config cfg;
   graphene::app::parse_pq_release_keys( "{\"threshold\":3,\"keys\":[\"" + std::string( commitment( lattice_a ) )
                                         + "\",\"" + std::string( commitment( hash_h ) ) + "\"]}", cfg );
   BOOST_CHECK_EQUAL( cfg.threshold, 3u );
   BOOST_CHECK( cfg.keys == flat_set<public_key_type>( { commitment( lattice_a ), commitment( hash_h ) } ) );
   const std::string ecdsa = std::string( public_key_type( fc::ecc::private_key::regenerate(
                                             fc::sha256::hash( std::string( "e" ) ) ).get_public_key() ) );
   BOOST_CHECK_THROW( graphene::app::parse_pq_release_keys( "{\"keys\":[\"" + ecdsa + "\"]}", cfg ), fc::exception );

   const auto set = make_set( db.get_chain_id(), { { 7, fc::sha256::hash( std::string( "b7" ) ) } }, { lattice_a, hash_h } );
   const std::string one = fc::json::to_string( set );
   BOOST_CHECK_EQUAL( graphene::app::parse_pq_release_checkpoints( one ).size(), 1u );
   BOOST_CHECK_EQUAL( graphene::app::parse_pq_release_checkpoints( "[" + one + "," + one + "]" ).size(), 2u );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
