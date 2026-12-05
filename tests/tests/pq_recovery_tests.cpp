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
// Recovery commitments and the light profile (BSIP PQ-D sections 1 and 9, PQ-F section 1.2).

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   fc::pq::private_key pq_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( label ) );
   }
   const public_key_type lattice_c = pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_65, "l" ).get_public_key() );
   const public_key_type lattice87_c = pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_87, "l87" ).get_public_key() );
   const public_key_type hash_c =
         pq_commitment_key( pq_key( fc::pq::scheme::slh_dsa_sha2_128f, "h" ).get_public_key() );

   authority dual_family_authority()
   {
      authority a;
      a.weight_threshold = 2;
      a.key_auths[lattice_c] = 1;
      a.key_auths[hash_c] = 1;
      return a;
   }

   pq_recovery_commitment_type test_commitment( const std::string& label )
   {
      const auto recovery = pq_key( fc::pq::scheme::slh_dsa_shake_256s, label );
      return to_recovery_commitment(
            fc::pq::recovery_commitment( recovery.get_public_key(), std::vector<char>( 32, 's' ) ) );
   }

   struct pq_recovery_fixture : database_fixture
   {
      processed_transaction push_unsigned( const operation& op )
      {
         signed_transaction t;
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         return PUSH_TX( db, t, ~0 );
      }

      void pass( fc::time_point_sec hf )
      {
         generate_blocks( hf );
         generate_block();
      }

      const pending_authority_change_object* pending_of( account_id_type a )const
      {
         const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
         const auto itr = idx.lower_bound( a );
         return ( itr != idx.end() && itr->account == a ) ? &*itr : nullptr;
      }

      void make_due( const pending_authority_change_object& c )
      {
         generate_blocks( c.effective_time );
         db.modify( c, [this]( pending_authority_change_object& o ) {
            o.effective_block_num = db.head_block_num() + 1;
         } );
         generate_block();
      }

      void set_owner_now( account_id_type a, const authority& owner )
      {
         db.modify( a( db ), [&owner]( account_object& o ) { o.owner = owner; } );
      }
   };
}

BOOST_FIXTURE_TEST_SUITE( pq_recovery_tests, pq_recovery_fixture )

BOOST_AUTO_TEST_CASE( commitment_serialization )
{ try {
   const auto c = test_commitment( "r" );
   BOOST_CHECK( is_set( c ) );
   BOOST_CHECK( !is_set( pq_recovery_commitment_type() ) );
   account_update_operation up;
   up.account = account_id_type( 7 );
   up.extensions.value.recovery_commitment = c;
   BOOST_CHECK( up.is_owner_update() );
   const auto copy = fc::json::from_string( fc::json::to_string( up ) ).as<account_update_operation>( 20 );
   BOOST_CHECK( *copy.extensions.value.recovery_commitment == c );
   BOOST_CHECK( fc::raw::unpack<account_update_operation>( fc::raw::pack( up ) ).extensions.value.recovery_commitment
                == up.extensions.value.recovery_commitment );

   // account_create: an all-zero commitment is meaningless
   account_create_operation ac = make_account( "x" );
   ac.extensions.value.recovery_commitment = pq_recovery_commitment_type();
   BOOST_CHECK_THROW( ac.validate(), fc::exception );
   ac.extensions.value.recovery_commitment = c;
   BOOST_CHECK_NO_THROW( ac.validate() );

   recovery_commitment_confirm_operation conf;
   conf.account = account_id_type( 7 );
   BOOST_CHECK_NO_THROW( conf.validate() );
   flat_set<account_id_type> active, owner;
   vector<authority> other;
   operation_get_required_authorities( conf, active, owner, other, false );
   BOOST_CHECK( owner.count( account_id_type( 7 ) ) == 1 );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( commitment_at_creation_needs_confirmation )
{ try {
   auto create = make_account( "rec-alice", public_key_type( init_account_priv_key.get_public_key() ) );
   create.extensions.value.recovery_commitment = test_commitment( "alice" );
   GRAPHENE_REQUIRE_THROW( push_unsigned( create ), fc::exception );   // before HF-PQ1
   recovery_commitment_confirm_operation conf;
   conf.account = committee_account;
   GRAPHENE_REQUIRE_THROW( push_unsigned( conf ), fc::exception );

   pass( HARDFORK_PQ1_TIME );
   push_unsigned( create );
   const auto& alice = get_account( "rec-alice" );
   const account_id_type alice_id = alice.get_id();
   BOOST_CHECK( alice.recovery_commitment == test_commitment( "alice" ) );
   BOOST_CHECK( !alice.recovery_confirmed );

   // the registrar's commitment needs the account's own dual-family owner
   conf.account = alice_id;
   GRAPHENE_REQUIRE_THROW( push_unsigned( conf ), fc::exception );     // ECDSA owner
   generate_block();
   set_owner_now( alice_id, dual_family_authority() );
   generate_block();
   push_unsigned( conf );
   BOOST_CHECK( alice_id( db ).recovery_confirmed );
   GRAPHENE_REQUIRE_THROW( push_unsigned( conf ), fc::exception );     // nothing left to confirm
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( commitment_update_is_owner_change )
{ try {
   ACTORS( (alice) );
   pass( HARDFORK_PQ1_TIME );

   account_update_operation up;
   up.account = alice_id;
   up.extensions.value.recovery_commitment = test_commitment( "alice" );
   push_unsigned( up );
   const auto* c = pending_of( alice_id );
   BOOST_REQUIRE( c != nullptr );
   BOOST_CHECK( c->is_owner_change );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );
   make_due( *c );
   BOOST_CHECK( alice_id( db ).recovery_commitment == test_commitment( "alice" ) );
   BOOST_CHECK( alice_id( db ).recovery_confirmed );   // set by the owner itself

   // all zero clears it, also as an owner change
   up.extensions.value.recovery_commitment = pq_recovery_commitment_type();
   push_unsigned( up );
   c = pending_of( alice_id );
   BOOST_REQUIRE( c != nullptr );
   make_due( *c );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );
   BOOST_CHECK( !alice_id( db ).recovery_confirmed );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( light_profile_after_pq2 )
{ try {
   ACTORS( (alice)(bob) );
   pass( HARDFORK_PQ2_TIME );

   account_update_operation light;
   light.account = alice_id;
   light.active = authority( 1, lattice_c, 1 );   // ML-DSA-65 only

   // needs a confirmed recovery commitment and a dual-family owner
   GRAPHENE_REQUIRE_THROW( push_unsigned( light ), fc::exception );
   generate_block();
   db.modify( alice_id( db ), []( account_object& a ) {
      a.recovery_commitment = test_commitment( "alice" );
      a.recovery_confirmed = false;
   } );
   set_owner_now( alice_id, dual_family_authority() );
   generate_block();
   GRAPHENE_REQUIRE_THROW( push_unsigned( light ), fc::exception );   // unconfirmed
   generate_block();
   db.modify( alice_id( db ), []( account_object& a ) { a.recovery_confirmed = true; } );
   generate_block();
   push_unsigned( light );
   BOOST_CHECK( pending_of( alice_id ) != nullptr );

   // only ML-DSA-65 keys qualify
   account_update_operation not_light = light;
   not_light.account = bob_id;
   generate_block();
   db.modify( bob_id( db ), []( account_object& a ) {
      a.recovery_commitment = test_commitment( "bob" );
      a.recovery_confirmed = true;
   } );
   set_owner_now( bob_id, dual_family_authority() );
   generate_block();
   not_light.active = authority( 1, lattice87_c, 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_light ), fc::exception );
   not_light.active = authority( 1, lattice_c, 1 );
   not_light.active->key_auths[public_key_type( bob_private_key.get_public_key() )] = 1;
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_light ), fc::exception );
   // a single-family owner in the same update disqualifies it
   not_light.active = authority( 1, lattice_c, 1 );
   not_light.owner = authority( 1, hash_c, 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_light ), fc::exception );
   not_light.owner.reset();
   push_unsigned( not_light );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( new_accounts_need_commitment_after_pq2 )
{ try {
   pass( HARDFORK_PQ2_TIME );
   auto create = make_account( "pq2-new" );
   create.owner = dual_family_authority();
   create.active = dual_family_authority();
   GRAPHENE_REQUIRE_THROW( push_unsigned( create ), fc::exception );   // PQ-F section 1.2
   create.extensions.value.recovery_commitment = test_commitment( "new" );
   push_unsigned( create );
   BOOST_CHECK( !get_account( "pq2-new" ).recovery_confirmed );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
