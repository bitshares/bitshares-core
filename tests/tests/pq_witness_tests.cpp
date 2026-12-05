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

// Post-quantum block signing keys of witnesses (BSIP PQ-A section 5, PQ-B section 4).

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/witness_object.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   const fc::pq::private_key wl = fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_65,
                                                                  fc::sha256::hash( std::string( "witness-l" ) ) );
   const fc::pq::private_key wh = fc::pq::private_key::from_seed( fc::pq::scheme::slh_dsa_sha2_128f,
                                                                  fc::sha256::hash( std::string( "witness-h" ) ) );
   const public_key_type wl_c = pq_commitment_key( wl.get_public_key() );
   const public_key_type wh_c = pq_commitment_key( wh.get_public_key() );

   struct pq_witness_fixture : database_fixture
   {
      void pass_pq1()
      {
         generate_blocks( HARDFORK_PQ1_TIME );
         generate_block();
      }

      /// Gives the next scheduled witness post-quantum keys (directly, no pending transactions)
      witness_id_type next_witness_with_keys( const flat_set<public_key_type>& keys )
      {
         const witness_id_type w = db.get_scheduled_witness( 1 );
         db.modify( w( db ), [&keys]( witness_object& o ) { o.pq_signing_keys = keys; } );
         return w;
      }

      signed_block produce( const vector<fc::pq::private_key>& keys )
      {
         return db.generate_block( db.get_slot_time( 1 ), db.get_scheduled_witness( 1 ), init_account_priv_key,
                                   keys, database::skip_nothing );
      }
   };
}

BOOST_FIXTURE_TEST_SUITE( pq_witness_tests, pq_witness_fixture )

BOOST_AUTO_TEST_CASE( key_operation_validation )
{
   witness_update_pq_keys_operation op;
   op.fee = asset( 0 );
   BOOST_CHECK_NO_THROW( op.validate() );                    // empty: removes the keys
   op.pq_signing_keys = { wl_c };
   BOOST_CHECK_NO_THROW( op.validate() );
   op.pq_signing_keys = { wl_c, wh_c };
   BOOST_CHECK_NO_THROW( op.validate() );
   const auto wl2 = pq_commitment_key( fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_87,
                                       fc::sha256::hash( std::string( "x" ) ) ).get_public_key() );
   op.pq_signing_keys = { wl_c, wl2 };                        // two lattice keys
   BOOST_CHECK_THROW( op.validate(), fc::exception );
   op.pq_signing_keys = { public_key_type( init_account_priv_key.get_public_key() ) };  // ECDSA
   BOOST_CHECK_THROW( op.validate(), fc::exception );
}

BOOST_AUTO_TEST_CASE( block_signature_round_trip )
{ try {
   signed_block b;
   b.timestamp = fc::time_point_sec( 1700000000 );
   const auto d0 = b.pq_digest();
   b.sign_pq( { wl, wh } );
   BOOST_REQUIRE( b.extensions.value.pq_witness_signatures.valid() );
   BOOST_CHECK( b.pq_digest() == d0 );                       // independent of the signatures
   BOOST_CHECK( b.digest() != signed_block().digest() );
   BOOST_CHECK( b.pq_signees() == flat_set<public_key_type>( { wl_c, wh_c } ) );
   // a disabled scheme provides no key: the signature is invalid
   BOOST_CHECK_THROW( b.pq_signees( { static_cast<uint8_t>( fc::pq::scheme::slh_dsa_sha2_128f ) } ),
                      fc::exception );

   // serialization and JSON keep the signatures; the block id covers them
   const auto copy = fc::raw::unpack<signed_block>( fc::raw::pack( b ) );
   BOOST_CHECK( copy.pq_signees() == b.pq_signees() );
   const auto json_copy = fc::json::from_string( fc::json::to_string( b ) ).as<signed_block>( 200 );
   BOOST_CHECK( json_copy.pq_signees() == b.pq_signees() );
   signed_block unsigned_b;
   unsigned_b.timestamp = b.timestamp;
   BOOST_CHECK( copy.id() != unsigned_b.id() );

   // tampering with the header breaks the signatures
   auto tampered = copy;
   tampered.timestamp += 1;
   BOOST_CHECK_THROW( tampered.pq_signees(), fc::exception );
   // duplicates are rejected
   auto dup = copy;
   dup.extensions.value.pq_witness_signatures->push_back( dup.extensions.value.pq_witness_signatures->front() );
   BOOST_CHECK_THROW( dup.pq_signees(), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( blocks_need_all_witness_keys )
{ try {
   pass_pq1();
   next_witness_with_keys( { wl_c, wh_c } );

   // missing or partial post-quantum signatures: the block is rejected
   GRAPHENE_REQUIRE_THROW( produce( {} ), fc::exception );
   GRAPHENE_REQUIRE_THROW( produce( { wl } ), fc::exception );

   const auto b = produce( { wl, wh } );
   BOOST_REQUIRE( b.extensions.value.pq_witness_signatures.valid() );
   BOOST_CHECK_EQUAL( b.extensions.value.pq_witness_signatures->size(), 2u );
   BOOST_CHECK( b.pq_signees() == flat_set<public_key_type>( { wl_c, wh_c } ) );
   BOOST_CHECK( db.head_block_id() == b.id() );

   // A block of a witness without keys must not carry post-quantum signatures
   const witness_id_type w = db.get_scheduled_witness( 1 );
   BOOST_REQUIRE( w( db ).pq_signing_keys.empty() );
   db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys = { wl_c }; } );
   signed_block forged = produce( { wl } );
   db.pop_block();
   db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys.clear(); } );
   forged.sign( init_account_priv_key );
   GRAPHENE_REQUIRE_THROW( PUSH_BLOCK( db, fc::raw::unpack<signed_block>( fc::raw::pack( forged ) ) ),
                           fc::exception );

   // PQ-B section 4: with the hash-based scheme disabled, only the lattice key signs
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_options = pq_chain_options();
      p.parameters.extensions.value.pq_options->disabled_pq_schemes =
            { static_cast<uint8_t>( fc::pq::scheme::slh_dsa_sha2_128f ) };
   } );
   next_witness_with_keys( { wl_c, wh_c } );
   const auto c = produce( { wl, wh } );
   BOOST_REQUIRE( c.extensions.value.pq_witness_signatures.valid() );
   BOOST_CHECK_EQUAL( c.extensions.value.pq_witness_signatures->size(), 1u );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( no_pq_witness_signatures_before_hardfork )
{ try {
   generate_block();
   signed_block b = produce( {} );
   db.pop_block();
   b.sign_pq( { wl } );
   b.sign( init_account_priv_key );
   GRAPHENE_REQUIRE_THROW( PUSH_BLOCK( db, fc::raw::unpack<signed_block>( fc::raw::pack( b ) ) ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( key_operation_is_delayed )
{ try {
   const witness_object& w = *db.get_index_type<witness_index>().indices().get<by_id>().begin();
   const witness_id_type wid = w.get_id();
   witness_update_pq_keys_operation op;
   op.witness = wid;
   op.witness_account = w.witness_account;
   op.pq_signing_keys = { wl_c, wh_c };

   auto push = [&]() {
      signed_transaction t;
      t.operations.push_back( op );
      for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
      graphene::chain::test::set_expiration( db, t );
      PUSH_TX( db, t, ~0 );
   };
   GRAPHENE_REQUIRE_THROW( push(), fc::exception );   // before HF-PQ1

   pass_pq1();
   push();
   BOOST_CHECK( wid( db ).pq_signing_keys.empty() );
   const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
   const auto itr = idx.lower_bound( op.witness_account );
   BOOST_REQUIRE( itr != idx.end() && itr->account == op.witness_account );
   BOOST_CHECK( itr->op.is_type<witness_update_pq_keys_operation>() );
   const auto change = itr->get_id();

   generate_blocks( change( db ).effective_time );
   db.modify( change( db ), [this]( pending_authority_change_object& o ) {
      o.effective_block_num = db.head_block_num() + 1;
   } );
   // the next block may be produced by this witness after the change: provide its keys
   produce( { wl, wh } );
   BOOST_CHECK( db.find( change ) == nullptr );
   BOOST_CHECK( wid( db ).pq_signing_keys == op.pq_signing_keys );
   db.modify( wid( db ), []( witness_object& o ) { o.pq_signing_keys.clear(); } );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
