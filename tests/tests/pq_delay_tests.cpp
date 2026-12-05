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

// Delayed authority changes (BSIP PQ-C sections 1 to 5): pending changes, execution, cancel,
// limits, halt-safe delays and exemptions.

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_rules.hpp>
#include <graphene/chain/witness_object.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   struct pq_delay_fixture : database_fixture
   {
      /// pending_change_executed_operation of applied blocks (applied operations are cleared at
      /// the end of each block)
      vector<pending_change_executed_operation> executed;
      boost::signals2::scoped_connection executed_conn;

      pq_delay_fixture()
      {
         executed_conn = db.applied_block.connect( [this]( const signed_block& ) {
            for( const auto& o : db.get_applied_operations() )
               if( o.valid() && o->op.is_type<pending_change_executed_operation>() )
                  executed.push_back( o->op.get<pending_change_executed_operation>() );
         } );
      }

      void pass_pq1()
      {
         generate_blocks( HARDFORK_PQ1_TIME );
         generate_block();
      }

      processed_transaction push_unsigned( const operation& op )
      {
         signed_transaction t;
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         return PUSH_TX( db, t, ~0 );
      }

      vector<const pending_authority_change_object*> pending_of( account_id_type a )
      {
         vector<const pending_authority_change_object*> r;
         const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
         for( auto itr = idx.lower_bound( a ); itr != idx.end() && itr->account == a; ++itr )
            r.push_back( &*itr );
         return r;
      }

      account_update_operation set_active( account_id_type a, const public_key_type& k )
      {
         account_update_operation op;
         op.account = a;
         op.active = authority( 1, k, 1 );
         return op;
      }

      account_update_operation set_owner( account_id_type a, const public_key_type& k )
      {
         account_update_operation op;
         op.account = a;
         op.owner = authority( 1, k, 1 );
         return op;
      }

      /// Lets a pending change become due by time and lowers its block threshold to the next
      /// block (generating ~0.9 * delay / interval blocks would make the test slow)
      void make_due( const pending_authority_change_object& c )
      {
         generate_blocks( c.effective_time );
         db.modify( c, [this]( pending_authority_change_object& o ) {
            o.effective_block_num = db.head_block_num() + 1;
         } );
         generate_block();
      }

      bool executed_recorded( pending_authority_change_id_type id, bool success )
      {
         for( const auto& e : executed )
            if( e.change == id && e.success == success )
               return true;
         return false;
      }
   };

   const public_key_type key_a = public_key_type( fc::ecc::private_key::regenerate(
                                                  fc::sha256::hash( std::string( "pq-c-a" ) ) ).get_public_key() );
   const public_key_type key_b = public_key_type( fc::ecc::private_key::regenerate(
                                                  fc::sha256::hash( std::string( "pq-c-b" ) ) ).get_public_key() );
}

BOOST_FIXTURE_TEST_SUITE( pq_delay_tests, pq_delay_fixture )

BOOST_AUTO_TEST_CASE( halt_safe_block_count )
{
   BOOST_CHECK_EQUAL( pq_min_blocks_for_delay( 0, 3 ), 0u );
   BOOST_CHECK_EQUAL( pq_min_blocks_for_delay( 10, 3 ), 3u );         // ceil(9 / 3)
   BOOST_CHECK_EQUAL( pq_min_blocks_for_delay( 11, 3 ), 4u );         // ceil(9.9 / 3)
   BOOST_CHECK_EQUAL( pq_min_blocks_for_delay( GRAPHENE_PQ_SPENDING_CHANGE_DELAY, 3 ), 51840u );
   BOOST_CHECK_EQUAL( pq_min_blocks_for_delay( GRAPHENE_PQ_MIN_OWNER_CHANGE_DELAY, 3 ), 777600u );
}

BOOST_AUTO_TEST_CASE( immediate_before_hardfork )
{ try {
   ACTORS( (alice) )
   fund( alice, asset( 10000000 ) );
   push_unsigned( set_active( alice_id, key_a ) );
   BOOST_CHECK( alice_id( db ).active == authority( 1, key_a, 1 ) );
   BOOST_CHECK( pending_of( alice_id ).empty() );

   account_update_operation d;
   d.account = alice_id;
   d.extensions.value.owner_change_delay = 60 * 24 * 3600;
   GRAPHENE_REQUIRE_THROW( push_unsigned( d ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( active_change_is_delayed )
{ try {
   ACTORS( (alice) )
   fund( alice, asset( 10000000 ) );
   pass_pq1();
   const authority old_active = alice_id( db ).active;
   const share_type balance_before = get_balance( alice_id, asset_id_type() );

   const auto r = push_unsigned( set_active( alice_id, key_a ) );
   const auto pending = pending_of( alice_id );
   BOOST_REQUIRE_EQUAL( pending.size(), 1u );
   const auto change_id = pending.front()->get_id();
   BOOST_CHECK( r.operation_results.front().get<object_id_type>() == object_id_type( change_id ) );
   BOOST_CHECK( !pending.front()->is_owner_change );
   BOOST_CHECK( pending.front()->signed_by_ecdsa_only );
   BOOST_CHECK( pending.front()->effective_time == db.head_block_time() + GRAPHENE_PQ_SPENDING_CHANGE_DELAY );
   BOOST_CHECK( alice_id( db ).active == old_active );                     // old authority stays valid
   BOOST_CHECK( get_balance( alice_id, asset_id_type() ) <= balance_before );  // fee (zero here) paid now
   BOOST_CHECK( pending.front()->op.get<account_update_operation>().fee.amount == 0 );

   generate_block();
   // Halt-safe: the time passes in one jump, but too few blocks follow
   generate_blocks( change_id( db ).effective_time );
   generate_block();
   BOOST_REQUIRE( db.find( change_id ) != nullptr );
   BOOST_CHECK( alice_id( db ).active == old_active );

   const share_type balance_at_execution = get_balance( alice_id, asset_id_type() );
   make_due( change_id( db ) );
   BOOST_CHECK( db.find( change_id ) == nullptr );
   BOOST_CHECK( alice_id( db ).active == authority( 1, key_a, 1 ) );
   BOOST_CHECK( executed_recorded( change_id, true ) );
   BOOST_CHECK( get_balance( alice_id, asset_id_type() ) == balance_at_execution );   // no second fee
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( owner_change_cancel_and_limits )
{ try {
   ACTORS( (alice)(bob) )
   fund( alice, asset( 10000000 ) );
   pass_pq1();
   const authority old_owner = alice_id( db ).owner;

   push_unsigned( set_owner( alice_id, key_a ) );
   auto pending = pending_of( alice_id );
   BOOST_REQUIRE_EQUAL( pending.size(), 1u );
   BOOST_CHECK( pending.front()->is_owner_change );
   BOOST_CHECK( pending.front()->effective_time == db.head_block_time() + GRAPHENE_PQ_MIN_OWNER_CHANGE_DELAY );
   const auto owner_change = pending.front()->get_id();

   // At most one pending owner change
   GRAPHENE_REQUIRE_THROW( push_unsigned( set_owner( alice_id, key_b ) ), fc::exception );

   // At most four other pending changes
   for( int i = 0; i < GRAPHENE_PQ_MAX_PENDING_OTHER_CHANGES; ++i )
      push_unsigned( set_active( alice_id, i % 2 ? key_a : key_b ) );
   GRAPHENE_REQUIRE_THROW( push_unsigned( set_active( alice_id, key_a ) ), fc::exception );
   BOOST_CHECK_EQUAL( pending_of( alice_id ).size(), 5u );

   // Cancel: needs the account, needs an existing change of this account
   pending_change_cancel_operation c;
   c.account = bob_id;
   c.change = owner_change;
   GRAPHENE_REQUIRE_THROW( push_unsigned( c ), fc::exception );
   c.account = alice_id;
   push_unsigned( c );
   BOOST_CHECK( db.find( owner_change ) == nullptr );
   GRAPHENE_REQUIRE_THROW( push_unsigned( c ), fc::exception );
   BOOST_CHECK( alice_id( db ).owner == old_owner );

   // The cancel needs the owner authority (the fee payer is always listed as active as well;
   // the owner authority satisfies both)
   flat_set<account_id_type> active, owner;
   vector<authority> other;
   operation_get_required_authorities( c, active, owner, other, false );
   BOOST_CHECK( owner.count( alice_id ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( owner_change_delay_extension )
{ try {
   ACTORS( (alice) )
   fund( alice, asset( 10000000 ) );
   pass_pq1();

   // Raising takes effect immediately and needs the owner authority
   account_update_operation d;
   d.account = alice_id;
   d.extensions.value.owner_change_delay = 60 * 24 * 3600;
   BOOST_CHECK( d.is_owner_update() );
   push_unsigned( d );
   BOOST_CHECK_EQUAL( alice_id( db ).owner_change_delay, 60u * 24 * 3600 );
   BOOST_CHECK( pending_of( alice_id ).empty() );

   // Owner changes now wait the longer delay
   push_unsigned( set_owner( alice_id, key_a ) );
   BOOST_REQUIRE_EQUAL( pending_of( alice_id ).size(), 1u );
   BOOST_CHECK( pending_of( alice_id ).front()->effective_time == db.head_block_time() + 60 * 24 * 3600 );
   pending_change_cancel_operation c;
   c.account = alice_id;
   c.change = pending_of( alice_id ).front()->get_id();
   push_unsigned( c );

   // Lowering is an owner change with the current delay
   d.extensions.value.owner_change_delay = 0;
   push_unsigned( d );
   BOOST_REQUIRE_EQUAL( pending_of( alice_id ).size(), 1u );
   BOOST_CHECK( pending_of( alice_id ).front()->is_owner_change );
   BOOST_CHECK_EQUAL( alice_id( db ).owner_change_delay, 60u * 24 * 3600 );
   make_due( *pending_of( alice_id ).front() );
   BOOST_CHECK_EQUAL( alice_id( db ).owner_change_delay, 0u );

   // Upper bound
   d.extensions.value.owner_change_delay = GRAPHENE_PQ_MAX_OWNER_CHANGE_DELAY + 1;
   GRAPHENE_REQUIRE_THROW( d.validate(), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( other_delayed_operations_and_exemptions )
{ try {
   ACTORS( (alice)(bob) )
   fund( alice, asset( 10000000 ) );
   pass_pq1();

   // Votes alone apply immediately; a memo key change is delayed
   account_update_operation u;
   u.account = alice_id;
   u.new_options = alice_id( db ).options;
   push_unsigned( u );
   BOOST_CHECK( pending_of( alice_id ).empty() );
   u.new_options->memo_key = key_a;
   push_unsigned( u );
   BOOST_CHECK_EQUAL( pending_of( alice_id ).size(), 1u );
   BOOST_CHECK( alice_id( db ).options.memo_key != key_a );

   // Witness signing key
   const witness_object& w = *db.get_index_type<witness_index>().indices().get<by_id>().begin();
   witness_update_operation wu;
   wu.witness = w.get_id();
   wu.witness_account = w.witness_account;
   wu.new_url = "https://example.org";
   push_unsigned( wu );
   BOOST_CHECK( pending_of( w.witness_account ).empty() );
   BOOST_CHECK_EQUAL( w.url, "https://example.org" );
   wu.new_url.reset();
   wu.new_signing_key = key_b;
   push_unsigned( wu );
   BOOST_CHECK_EQUAL( pending_of( w.witness_account ).size(), 1u );
   BOOST_CHECK( w.signing_key != key_b );

   // Withdraw permissions
   withdraw_permission_create_operation wp;
   wp.withdraw_from_account = alice_id;
   wp.authorized_account = bob_id;
   wp.withdrawal_limit = asset( 100 );
   wp.withdrawal_period_sec = 3600;
   wp.periods_until_expiration = 10;
   wp.period_start_time = db.head_block_time() + 3600;
   push_unsigned( wp );
   BOOST_CHECK_EQUAL( pending_of( alice_id ).size(), 2u );

   // Exempt: special accounts and canary accounts
   BOOST_CHECK( !pq_classify_change( db, set_active( GRAPHENE_COMMITTEE_ACCOUNT, key_a ) ).valid() );
   BOOST_CHECK( !pq_classify_change( db, set_active( GRAPHENE_PROXY_TO_SELF_ACCOUNT, key_a ) ).valid() );
   const auto& canaries = db.get_global_properties().pq_state.canary_accounts;
   BOOST_REQUIRE( !canaries.empty() );
   BOOST_CHECK( !pq_classify_change( db, set_active( canaries.begin()->first, key_a ) ).valid() );
   BOOST_CHECK( pq_classify_change( db, set_active( bob_id, key_a ) ).valid() );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( delayed_change_in_proposal_and_failure )
{ try {
   ACTORS( (alice)(bob) )
   fund( alice, asset( 10000000 ) );
   pass_pq1();

   // The delay starts when the proposal executes
   proposal_create_operation p;
   p.fee_paying_account = alice_id;
   p.proposed_ops.emplace_back( set_active( alice_id, key_a ) );
   p.expiration_time = db.head_block_time() + 3600;
   const auto r = push_unsigned( p );
   const proposal_id_type pid( r.operation_results.front().get<object_id_type>() );
   proposal_update_operation pu;
   pu.fee_paying_account = alice_id;
   pu.proposal = pid;
   pu.active_approvals_to_add = { alice_id };
   push_unsigned( pu );
   BOOST_CHECK( db.find( pid ) == nullptr );
   auto pending = pending_of( alice_id );
   BOOST_REQUIRE_EQUAL( pending.size(), 1u );
   BOOST_CHECK( pending.front()->signed_by_ecdsa_only );
   BOOST_CHECK( alice_id( db ).active != authority( 1, key_a, 1 ) );

   // A change that is no longer valid when due fails without effect (here: the limit of
   // authority members was lowered in the meantime)
   db.modify( db.get_global_properties(), []( global_property_object& gp ) {
      gp.parameters.maximum_authority_membership = 1;
   } );
   account_update_operation two = set_active( alice_id, key_a );
   two.active = authority( 1, key_a, 1, key_b, 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( two ), fc::exception );   // checked at submission
   db.modify( db.get_global_properties(), []( global_property_object& gp ) {
      gp.parameters.maximum_authority_membership = 10;
   } );
   push_unsigned( two );
   const auto failing = pending_of( alice_id ).back()->get_id();
   generate_block();   // direct changes below must not land in the pending transaction session
   db.modify( db.get_global_properties(), []( global_property_object& gp ) {
      gp.parameters.maximum_authority_membership = 1;
   } );
   make_due( failing( db ) );
   BOOST_CHECK( db.find( failing ) == nullptr );
   BOOST_CHECK( executed_recorded( failing, false ) );
   BOOST_CHECK( alice_id( db ).active != *two.active );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
