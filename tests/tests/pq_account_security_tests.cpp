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
// Co-signed owner changes, sentinels and vault accounts (BSIP PQ-D sections 2, 7 and 8).

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_recovery_object.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   fc::pq::private_key pq_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( label ) );
   }
   const public_key_type lattice_c = pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_65, "l" ).get_public_key() );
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

   const fc::pq::private_key recovery_key = pq_key( fc::pq::scheme::slh_dsa_shake_256s, "recovery" );
   const fc::sha256 test_salt = fc::sha256::hash( std::string( "salt" ) );

   public_key_type new_key( const std::string& label )
   {
      return public_key_type( fc::ecc::private_key::regenerate( fc::sha256::hash( label ) ).get_public_key() );
   }

   struct pq_account_security_fixture : database_fixture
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

      vector<pending_authority_change_id_type> pendings_of( account_id_type a )const
      {
         vector<pending_authority_change_id_type> result;
         const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
         for( auto itr = idx.lower_bound( a ); itr != idx.end() && itr->account == a; ++itr )
            result.push_back( itr->get_id() );
         return result;
      }

      const pending_authority_change_object& last_pending_of( account_id_type a )const
      {
         const auto ids = pendings_of( a );
         BOOST_REQUIRE( !ids.empty() );
         return ids.back()( db );
      }

      /// takes a copy: generating blocks re-applies pending transactions, which recreates the objects
      void make_due( const pending_authority_change_object& c )
      {
         const auto id = c.get_id();
         generate_blocks( c.effective_time );
         db.modify( id( db ), [this]( pending_authority_change_object& o ) {
            o.effective_block_num = db.head_block_num() + 1;
         } );
         generate_block();
      }

      /// a confirmed commitment of recovery_key and a dual-family owner, set directly
      void give_commitment( account_id_type a )
      {
         generate_block();
         db.modify( a( db ), []( account_object& o ) {
            o.recovery_commitment = recovery_commitment_of( recovery_key.get_public_key(), test_salt );
            o.recovery_confirmed = true;
            o.owner = dual_family_authority();
         } );
         generate_block();
      }

      pending_change_recovery_operation recovery_key_op( account_id_type account, account_id_type payer,
                                                         pending_authority_change_id_type change, bool cancel )
      {
         pending_change_recovery_operation op;
         op.fee_paying_account = payer;
         op.account = account;
         op.change = change;
         op.cancel = cancel;
         op.recovery_key = recovery_key.get_public_key();
         op.salt = test_salt;
         return op;
      }

      transfer_operation transfer_op( account_id_type from, account_id_type to, share_type amount )
      {
         transfer_operation op;
         op.from = from;
         op.to = to;
         op.amount = asset( amount );
         return op;
      }
   };
}

BOOST_FIXTURE_TEST_SUITE( pq_account_security_tests, pq_account_security_fixture )

BOOST_AUTO_TEST_CASE( operation_validation )
{ try {
   const account_id_type self( 5 );
   flat_set<account_id_type> sentinels;
   BOOST_CHECK_NO_THROW( validate_sentinels( sentinels, self ) );
   sentinels.insert( self );
   BOOST_CHECK_THROW( validate_sentinels( sentinels, self ), fc::exception );
   sentinels.clear();
   for( uint64_t i = 10; i < 10 + pq_max_sentinels + 1; ++i )
      sentinels.insert( account_id_type( i ) );
   BOOST_CHECK_THROW( validate_sentinels( sentinels, self ), fc::exception );

   BOOST_CHECK_NO_THROW( validate_vault_delay( 0 ) );
   BOOST_CHECK_NO_THROW( validate_vault_delay( pq_min_vault_delay ) );
   BOOST_CHECK_THROW( validate_vault_delay( 3600 ), fc::exception );
   BOOST_CHECK_THROW( validate_vault_delay( GRAPHENE_PQ_MAX_OWNER_CHANGE_DELAY + 1 ), fc::exception );

   account_update_operation update;
   update.account = self;
   update.extensions.value.vault_delay = 0;
   BOOST_CHECK_NO_THROW( update.validate() );
   BOOST_CHECK( update.is_owner_update() );
   update.extensions.value.vault_delay = 3600;
   BOOST_CHECK_THROW( update.validate(), fc::exception );

   sentinel_freeze_operation freeze;
   freeze.sentinel = freeze.account = self;
   BOOST_CHECK_THROW( freeze.validate(), fc::exception );

   pending_change_recovery_operation op;
   op.recovery_key = recovery_key.get_public_key();
   BOOST_CHECK_NO_THROW( op.validate() );
   vector<authority> other;
   op.get_required_authorities( other );
   BOOST_REQUIRE_EQUAL( other.size(), 1u );
   BOOST_CHECK( other[0].key_auths.count( pq_commitment_key( op.recovery_key ) ) == 1 );
   op.recovery_key = pq_key( fc::pq::scheme::ml_dsa_65, "x" ).get_public_key();
   BOOST_CHECK_THROW( op.validate(), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( cosigned_owner_change )
{ try {
   ACTORS( (alice)(bob) );
   pass( HARDFORK_PQ1_TIME );
   give_commitment( alice_id );

   account_update_operation change;
   change.account = alice_id;
   change.owner = authority( 1, new_key( "new owner" ), 1 );
   push_unsigned( change );
   const auto& owner_change = last_pending_of( alice_id );
   BOOST_REQUIRE( owner_change.is_owner_change );
   const auto owner_change_id = owner_change.get_id();
   BOOST_CHECK( owner_change.effective_time > owner_change.submitted_time + pq_cosigned_owner_change_delay );

   account_update_operation active_change;
   active_change.account = alice_id;
   active_change.active = authority( 1, new_key( "new active" ), 1 );
   push_unsigned( active_change );
   const auto active_change_id = last_pending_of( alice_id ).get_id();

   auto cosign = recovery_key_op( alice_id, bob_id, owner_change_id, false );
   auto wrong = cosign;
   wrong.salt = fc::sha256::hash( std::string( "other" ) );
   GRAPHENE_REQUIRE_THROW( push_unsigned( wrong ), fc::exception );
   GRAPHENE_REQUIRE_THROW( push_unsigned( recovery_key_op( alice_id, bob_id, active_change_id, false ) ),
                           fc::exception );                           // only owner changes
   push_unsigned( cosign );
   const auto& cosigned = owner_change_id( db );
   BOOST_CHECK( cosigned.effective_time == cosigned.submitted_time + pq_cosigned_owner_change_delay );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );      // spent
   GRAPHENE_REQUIRE_THROW( push_unsigned( cosign ), fc::exception );
   make_due( cosigned );
   BOOST_CHECK( alice_id( db ).owner == *change.owner );

   // the recovery key cancels a pending change (and is spent again)
   give_commitment( alice_id );
   BOOST_REQUIRE( db.find( active_change_id ) != nullptr );
   push_unsigned( recovery_key_op( alice_id, bob_id, active_change_id, true ) );
   BOOST_CHECK( db.find( active_change_id ) == nullptr );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( sentinels )
{ try {
   ACTORS( (alice)(bob)(sentry)(outsider) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer( committee_account, bob_id, asset( 1000000 ) );
   account_update_operation set;
   set.account = alice_id;
   set.extensions.value.sentinels = flat_set<account_id_type>{ sentry_id };
   GRAPHENE_REQUIRE_THROW( push_unsigned( set ), fc::exception );      // before HF-PQ1
   pass( HARDFORK_PQ1_TIME );

   // adding a sentinel is an owner change
   push_unsigned( set );
   BOOST_CHECK( last_pending_of( alice_id ).is_owner_change );
   make_due( last_pending_of( alice_id ) );
   BOOST_CHECK( alice_id( db ).sentinels == *set.extensions.value.sentinels );

   // removing takes 48 hours, and a sentinel cannot cancel it
   auto remove = set;
   remove.extensions.value.sentinels = flat_set<account_id_type>();
   push_unsigned( remove );
   const auto& removal = last_pending_of( alice_id );
   BOOST_CHECK( !removal.is_owner_change );
   BOOST_CHECK( removal.effective_time == db.head_block_time() + GRAPHENE_PQ_SPENDING_CHANGE_DELAY );
   sentinel_cancel_operation cancel;
   cancel.sentinel = sentry_id;
   cancel.account = alice_id;
   cancel.change = removal.get_id();
   GRAPHENE_REQUIRE_THROW( push_unsigned( cancel ), fc::exception );
   pending_change_cancel_operation owner_cancel;
   owner_cancel.account = alice_id;
   owner_cancel.change = removal.get_id();
   push_unsigned( owner_cancel );

   // a sentinel cancels other pending changes
   account_update_operation active_change;
   active_change.account = alice_id;
   active_change.active = authority( 1, new_key( "attacker" ), 1 );
   push_unsigned( active_change );
   cancel.change = last_pending_of( alice_id ).get_id();
   auto not_a_sentinel = cancel;
   not_a_sentinel.sentinel = outsider_id;
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_a_sentinel ), fc::exception );
   push_unsigned( cancel );
   BOOST_CHECK( pendings_of( alice_id ).empty() );

   // freezes: 7 days, at most twice per 30 days
   sentinel_freeze_operation freeze;
   freeze.sentinel = sentry_id;
   freeze.account = alice_id;
   const auto first_freeze = db.head_block_time();
   push_unsigned( freeze );
   GRAPHENE_REQUIRE_THROW( push_unsigned( transfer_op( alice_id, bob_id, 1 ) ), fc::exception );
   push_unsigned( transfer_op( bob_id, alice_id, 1 ) );                 // receiving works
   GRAPHENE_REQUIRE_THROW( push_unsigned( freeze ), fc::exception );   // frozen already
   generate_blocks( db.head_block_time() + pq_sentinel_freeze_duration );
   generate_block();
   push_unsigned( transfer_op( alice_id, bob_id, 1 ) );                 // expired
   push_unsigned( freeze );                                            // second freeze
   generate_blocks( db.head_block_time() + pq_sentinel_freeze_duration );
   generate_block();
   GRAPHENE_REQUIRE_THROW( push_unsigned( freeze ), fc::exception );   // limit reached
   generate_blocks( first_freeze + pq_sentinel_freeze_window );
   generate_block();
   push_unsigned( freeze );                                            // the first one aged out

   // the owner confirms the freeze, then lifts it
   sentinel_freeze_confirm_operation confirm;
   confirm.account = alice_id;
   GRAPHENE_REQUIRE_THROW( push_unsigned( confirm ), fc::exception );  // owner is not dual-family
   generate_block();
   db.modify( alice_id( db ), []( account_object& a ) { a.owner = dual_family_authority(); } );
   generate_block();
   auto lift = confirm;
   lift.lift = true;
   GRAPHENE_REQUIRE_THROW( push_unsigned( lift ), fc::exception );     // not confirmed
   push_unsigned( confirm );
   generate_blocks( db.head_block_time() + pq_sentinel_freeze_duration + 60 );
   generate_block();
   GRAPHENE_REQUIRE_THROW( push_unsigned( transfer_op( alice_id, bob_id, 1 ) ), fc::exception );
   push_unsigned( lift );
   push_unsigned( transfer_op( alice_id, bob_id, 1 ) );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( vault_accounts )
{ try {
   ACTORS( (alice)(bob)(sentry) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer( committee_account, bob_id, asset( 1000000 ) );
   account_update_operation make_vault;
   make_vault.account = alice_id;
   make_vault.extensions.value.vault_delay = 72 * 3600;
   GRAPHENE_REQUIRE_THROW( push_unsigned( make_vault ), fc::exception );   // before HF-PQ1
   pass( HARDFORK_PQ1_TIME );
   push_unsigned( make_vault );
   BOOST_CHECK( last_pending_of( alice_id ).is_owner_change );
   make_due( last_pending_of( alice_id ) );
   BOOST_CHECK_EQUAL( alice_id( db ).vault_delay, 72u * 3600 );
   generate_block();
   db.modify( alice_id( db ), [&]( account_object& a ) { a.sentinels = { sentry_id }; } );
   generate_block();

   // a transfer from the vault waits for the delay; one to it does not
   const auto alice_before = get_balance( alice_id, asset_id_type() );
   const auto bob_before = get_balance( bob_id, asset_id_type() );
   push_unsigned( transfer_op( alice_id, bob_id, 100 ) );
   const auto& delayed = last_pending_of( alice_id );
   BOOST_CHECK( delayed.is_vault_operation );
   BOOST_CHECK( !delayed.is_owner_change );
   BOOST_CHECK( delayed.effective_time == db.head_block_time() + 72 * 3600 );
   BOOST_CHECK_EQUAL( get_balance( alice_id, asset_id_type() ), alice_before );
   push_unsigned( transfer_op( bob_id, alice_id, 7 ) );
   BOOST_CHECK_EQUAL( get_balance( alice_id, asset_id_type() ), alice_before + 7 );
   make_due( delayed );
   BOOST_CHECK_EQUAL( get_balance( alice_id, asset_id_type() ), alice_before + 7 - 100 );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), bob_before - 7 + 100 );
   BOOST_CHECK( pendings_of( alice_id ).empty() );

   // more operations than the authority-change limit can wait at once
   for( int i = 0; i < 6; ++i )
      push_unsigned( transfer_op( alice_id, bob_id, 1 + i ) );
   auto ids = pendings_of( alice_id );
   BOOST_REQUIRE_EQUAL( ids.size(), 6u );

   // the owner, a sentinel and the recovery key can cancel them
   pending_change_cancel_operation owner_cancel;
   owner_cancel.account = alice_id;
   owner_cancel.change = ids[0];
   push_unsigned( owner_cancel );
   sentinel_cancel_operation sentinel_cancel;
   sentinel_cancel.sentinel = sentry_id;
   sentinel_cancel.account = alice_id;
   sentinel_cancel.change = ids[1];
   push_unsigned( sentinel_cancel );
   give_commitment( alice_id );
   push_unsigned( recovery_key_op( alice_id, bob_id, ids[2], true ) );   // not delayed for the payer
   BOOST_CHECK_EQUAL( pendings_of( alice_id ).size(), 3u );

   // an active authority change waits at least the vault delay
   account_update_operation active_change;
   active_change.account = alice_id;
   active_change.active = authority( 1, new_key( "new active" ), 1 );
   push_unsigned( active_change );
   BOOST_CHECK( !last_pending_of( alice_id ).is_vault_operation );
   BOOST_CHECK( last_pending_of( alice_id ).effective_time == db.head_block_time() + 72 * 3600 );

   // ending the vault is an owner change
   auto end_vault = make_vault;
   end_vault.extensions.value.vault_delay = 0;
   push_unsigned( end_vault );
   BOOST_CHECK( last_pending_of( alice_id ).is_owner_change );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
