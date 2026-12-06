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
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_rules.hpp>
#include <graphene/protocol/transaction_v2.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

// BSIP PQ-B section 4: behaviour while a post-quantum scheme is disabled

namespace {

   const uint8_t ml65 = static_cast<uint8_t>( fc::pq::scheme::ml_dsa_65 );

   fc::pq::private_key key_of( fc::pq::scheme s, const std::string& seed )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( seed ) );
   }

   struct family_loss_fixture : database_fixture
   {
      const fc::pq::private_key lattice_key = key_of( fc::pq::scheme::ml_dsa_65, "loss-l" );
      const fc::pq::private_key hash_key = key_of( fc::pq::scheme::slh_dsa_sha2_128f, "loss-h" );
      const public_key_type l = pq_commitment_key( lattice_key.get_public_key() );
      const public_key_type h = pq_commitment_key( hash_key.get_public_key() );

      void set_authorities( account_id_type acct, const authority& owner, const authority& active )
      {
         db.modify( acct( db ), [&]( account_object& a ) {
            a.owner = owner;
            a.active = active;
         } );
      }

      void disable_ml65()
      {
         pq_chain_options o;
         o.disabled_pq_schemes = { ml65 };
         db.modify( db.get_global_properties(), [&o]( global_property_object& gpo ) {
            gpo.parameters.extensions.value.pq_options = o;
         } );
      }

      signed_transaction_v2 transfer_v2( account_id_type from, account_id_type to, int64_t amount )
      {
         transfer_operation op;
         op.from = from;
         op.to = to;
         op.amount = asset( amount );
         signed_transaction_v2 trx;
         trx.operations.push_back( op );
         set_expiration( db, trx );
         return trx;
      }

      vector<const pending_authority_change_object*> pending_of( account_id_type a )
      {
         vector<const pending_authority_change_object*> r;
         const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
         for( auto itr = idx.lower_bound( a ); itr != idx.end() && itr->account == a; ++itr )
            r.push_back( &*itr );
         return r;
      }
   };

} // anonymous namespace

BOOST_FIXTURE_TEST_SUITE( pq_family_loss_tests, family_loss_fixture )

BOOST_AUTO_TEST_CASE( remaining_family_authority_rule )
{ try {
   const flat_set<uint8_t> disabled{ ml65 };
   const authority_lookup none = []( account_id_type ) -> const authority* { return nullptr; };
   const uint32_t depth = 2;
   const public_key_type l2 = pq_commitment_key( key_of( fc::pq::scheme::ml_dsa_87, "loss-l2" ).get_public_key() );
   const public_key_type e = fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "loss-e" ) ) )
                                 .get_public_key();

   // 2-of-2 dual-family: the hash key alone suffices
   const authority dual( 2, l, 1, h, 1 );
   const auto r = pq_remaining_family_authority( dual, disabled, none, depth );
   BOOST_REQUIRE( r.valid() );
   BOOST_CHECK_EQUAL( r->weight_threshold, 1u );
   BOOST_CHECK( r->key_auths.size() == 1 && r->key_auths.count( h ) );
   BOOST_CHECK( !pq_remaining_family_authority( dual, {}, none, depth ).valid() );   // nothing disabled
   BOOST_CHECK( pq_authority_needs_disabled_scheme( dual, disabled ) );

   // weights: l 2, h 2, ECDSA 1, threshold 4 -> h + e (threshold 2)
   const authority weighted( 4, l, 2, h, 2, e, 1 );
   const auto w = pq_remaining_family_authority( weighted, disabled, none, depth );
   BOOST_REQUIRE( w.valid() );
   BOOST_CHECK_EQUAL( w->weight_threshold, 2u );

   // a lattice key of a scheme that is not disabled stays; the disabled family still cannot
   // reach the lowered threshold (l2 + e = 2 < 3), so the hash-based key stays necessary
   const authority mixed( 4, l, 1, l2, 1, h, 2, e, 1 );
   BOOST_CHECK( is_dual_family_authority( mixed, none, depth ) );
   const auto m = pq_remaining_family_authority( mixed, disabled, none, depth );
   BOOST_REQUIRE( m.valid() );
   BOOST_CHECK_EQUAL( m->weight_threshold, 3u );
   BOOST_CHECK( m->key_auths.count( l2 ) && !m->key_auths.count( l ) );
   BOOST_CHECK( !can_be_satisfied_by_family( *m, fc::pq::family::lattice, none, depth ) );

   // not dual-family, or no key of a disabled scheme: no change
   const authority single( 1, l, 1 );
   BOOST_CHECK( !pq_remaining_family_authority( single, disabled, none, depth ).valid() );
   BOOST_CHECK( pq_authority_needs_disabled_scheme( single, disabled ) );
   const authority other( 2, l2, 1, h, 1 );
   BOOST_CHECK( !pq_remaining_family_authority( other, disabled, none, depth ).valid() );
   BOOST_CHECK( !pq_authority_needs_disabled_scheme( other, disabled ) );

   // an ECDSA key that reaches the threshold alone: the disabled key is not needed
   const authority with_ecdsa( 1, l, 1, e, 1 );
   BOOST_CHECK( !pq_authority_needs_disabled_scheme( with_ecdsa, disabled ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( dual_family_account_uses_remaining_family_with_delay )
{ try {
   ACTORS( (alice)(bob) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();
   set_authorities( alice_id, authority( 2, l, 1, h, 1 ), authority( 2, l, 1, h, 1 ) );
   generate_block();

   // before the disable the hash key alone is not enough
   {
      auto t = transfer_v2( alice_id, bob_id, 1000 );
      t.sign( hash_key, db.get_chain_id() );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }

   generate_block();   // closes the pending session the failed push opened
   disable_ml65();
   BOOST_CHECK( pq_account_lost_family( db, alice_id( db ) ) );
   BOOST_CHECK( !pq_account_frozen_by_disable( db, alice_id( db ) ) );
   {
      pq_authority_view view( db );
      BOOST_CHECK_EQUAL( view.active( alice_id )->weight_threshold, 1u );
      BOOST_CHECK( view.active( bob_id ) == &bob_id( db ).active );   // unaffected account
   }

   // the hash key alone now suffices, and the transfer is delayed by 72 h
   const auto bob_before = get_balance( bob_id, asset_id_type() );
   {
      auto t = transfer_v2( alice_id, bob_id, 1000 );
      t.sign( hash_key, db.get_chain_id() );
      PUSH_TX( db, t.to_signed_transaction() );
   }
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), bob_before );
   const auto pending = pending_of( alice_id );
   BOOST_REQUIRE_EQUAL( pending.size(), 1u );
   BOOST_CHECK( pending.front()->effective_time == db.head_block_time() + pq_family_loss_delay );
   BOOST_CHECK( pending.front()->is_vault_operation );
   const auto pending_id = pending.front()->get_id();

   // due by time; the block threshold is lowered to the next block (as in pq_delay_tests)
   generate_blocks( pending_id( db ).effective_time );
   db.modify( pending_id( db ), [this]( pending_authority_change_object& o ) {
      o.effective_block_num = db.head_block_num() + 1;
   } );
   generate_block();
   BOOST_CHECK( pending_of( alice_id ).empty() );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), bob_before + 1000 );

   // a signature of the disabled scheme is still rejected
   BOOST_CHECK( db.pq_disabled_schemes().count( ml65 ) );
   {
      auto t = transfer_v2( alice_id, bob_id, 1001 );
      t.sign( lattice_key, db.get_chain_id() );
      t.sign( hash_key, db.get_chain_id() );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( single_family_account_frozen )
{ try {
   ACTORS( (alice)(bob)(carol) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer( committee_account, carol_id, asset( 1000000 ) );
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();
   set_authorities( alice_id, authority( 1, l, 1 ), authority( 1, l, 1 ) );
   // carol: lattice active, hash-based owner: not frozen
   set_authorities( carol_id, authority( 1, h, 1 ), authority( 1, l, 1 ) );
   generate_block();
   BOOST_CHECK( !pq_account_frozen_by_disable( db, alice_id( db ) ) );   // nothing disabled yet

   disable_ml65();
   BOOST_CHECK( pq_account_frozen_by_disable( db, alice_id( db ) ) );
   BOOST_CHECK( !pq_account_lost_family( db, alice_id( db ) ) );
   BOOST_CHECK( !pq_account_frozen_by_disable( db, carol_id( db ) ) );
   BOOST_CHECK( !pq_account_frozen_by_disable( db, bob_id( db ) ) );     // ECDSA account

   // even without signature checks, operations of alice are rejected
   transfer_operation op;
   op.from = alice_id;
   op.to = bob_id;
   op.amount = asset( 1 );
   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );

   trx.clear();
   op.from = carol_id;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   PUSH_TX( db, trx, ~0 );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
