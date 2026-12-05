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

// Post-quantum governance (BSIP PQ-B): fast path for disabling lattice schemes (section 3),
// canaries (section 5), the freeze of value-moving operations while both families are
// disabled (section 5.3) and the emergency ECDSA sunset (PQ-F section 3).
//
// Nobody holds a canary private key, so claims are pushed with signature checks skipped: this is
// what a valid canary signature would look like to the rest of the chain logic, which by design
// does not depend on signature checking.

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/pq_rules.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/protocol/pq_canary.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   const uint8_t ml65  = static_cast<uint8_t>( fc::pq::scheme::ml_dsa_65 );
   const uint8_t slh_s = static_cast<uint8_t>( fc::pq::scheme::slh_dsa_sha2_128s );

   struct pq_canary_fixture : database_fixture
   {
      void pass_pq1()
      {
         generate_blocks( HARDFORK_PQ1_TIME );
         generate_block();
         BOOST_REQUIRE( HARDFORK_PQ1_PASSED( db.head_block_time() ) );
      }

      account_id_type canary_account( uint8_t canary )
      {
         for( const auto& e : db.get_global_properties().pq_state.canary_accounts )
            if( e.second == canary )
               return e.first;
         BOOST_FAIL( "canary account not found" );
         return account_id_type();
      }

      /// A claim: an operation authorised by the canary account (signature checks skipped)
      void claim( uint8_t canary, account_id_type to )
      {
         const account_id_type c = canary_account( canary );
         transfer( committee_account, c, asset( 100000 ) );
         signed_transaction t;
         transfer_operation op;
         op.from = c;
         op.to = to;
         op.amount = asset( 1 );
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         PUSH_TX( db, t, ~0 );
      }

      bool claim_recorded( uint8_t canary )
      {
         for( const auto& o : db.get_applied_operations() )
            if( o.valid() && o->op.is_type<canary_triggered_operation>()
                && o->op.get<canary_triggered_operation>().canary == canary )
               return true;
         return false;
      }

      flat_set<uint8_t> disabled_schemes()
      {
         const auto& o = db.get_global_properties().parameters.extensions.value.pq_options;
         return o.valid() ? o->disabled_pq_schemes : flat_set<uint8_t>();
      }

      /// Proposal of the committee to set @p params, with the given review period
      proposal_id_type propose_parameters( const chain_parameters& params, uint32_t review, account_id_type payer )
      {
         committee_member_update_global_parameters_operation cop;
         cop.new_parameters = params;
         proposal_create_operation p;
         p.fee_paying_account = payer;
         p.proposed_ops.emplace_back( cop );
         p.review_period_seconds = review;
         p.expiration_time = db.head_block_time() + review + 3600;
         signed_transaction t;
         t.operations.push_back( p );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         const auto r = PUSH_TX( db, t, ~0 );
         return proposal_id_type( r.operation_results.front().get<object_id_type>() );
      }

      void approve( proposal_id_type pid, const flat_set<account_id_type>& accounts )
      {
         proposal_update_operation u;
         u.fee_paying_account = *accounts.begin();
         u.proposal = pid;
         u.active_approvals_to_add = accounts;
         push_unsigned( u );
      }

      chain_parameters with_disabled( flat_set<uint8_t> ids )
      {
         chain_parameters p = db.get_global_properties().parameters;
         if( !p.extensions.value.pq_options.valid() )
            p.extensions.value.pq_options = pq_chain_options();
         p.extensions.value.pq_options->disabled_pq_schemes.insert( ids.begin(), ids.end() );
         return p;
      }

      void push_unsigned( const operation& op )
      {
         signed_transaction t;
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         PUSH_TX( db, t, ~0 );
      }
   };

}

BOOST_FIXTURE_TEST_SUITE( pq_governance_tests, pq_canary_fixture )

BOOST_AUTO_TEST_CASE( canary_keys_and_accounts )
{ try {
   const auto& canaries = pq_canaries();
   BOOST_REQUIRE_EQUAL( canaries.size(), 7u );
   flat_set<public_key_type> keys;
   for( const auto& c : canaries )
   {
      keys.insert( c.key );
      if( c.id == pq_canary_secp256k1 )
      {
         BOOST_CHECK( !is_pq_commitment( c.key ) );
         BOOST_CHECK_EQUAL( static_cast<uint8_t>( c.key.key_data[0] ), 0x02 );  // even y
      }
      else
      {
         BOOST_REQUIRE( pq_commitment_scheme( c.key ).valid() );
         BOOST_CHECK_EQUAL( static_cast<uint8_t>( *pq_commitment_scheme( c.key ) ), c.id );
      }
   }
   BOOST_CHECK_EQUAL( keys.size(), 7u );   // all distinct

   // A name taken before the hardfork gets a suffix
   create_account( "canary-mldsa65" );
   generate_block();
   BOOST_CHECK( db.get_global_properties().pq_state.canary_accounts.empty() );

   pass_pq1();
   const auto& state = db.get_global_properties().pq_state;
   BOOST_REQUIRE_EQUAL( state.canary_accounts.size(), 7u );
   for( const auto& c : canaries )
   {
      const account_object& a = canary_account( c.id )( db );
      const std::string expected = c.id == ml65 ? std::string( "canary-mldsa65-1" ) : c.account_name;
      BOOST_CHECK_EQUAL( a.name, expected );
      BOOST_CHECK( a.owner == authority( 1, c.key, 1 ) );
      BOOST_CHECK( a.active == authority( 1, c.key, 1 ) );
   }
   BOOST_CHECK( state.pending_canaries.empty() && state.fallen_canaries.empty() );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( canary_claim_disables_scheme )
{ try {
   ACTORS( (alice) )
   pass_pq1();

   // Funding a canary does not trigger it
   transfer( committee_account, canary_account( ml65 ), asset( 1000 ) );
   BOOST_CHECK( db.get_global_properties().pq_state.pending_canaries.empty() );

   claim( ml65, alice_id );
   BOOST_CHECK( claim_recorded( ml65 ) );
   const uint32_t effective = db.head_block_num() + 1 + pq_canary_delay_blocks;
   {
      const auto& pending = db.get_global_properties().pq_state.pending_canaries;
      BOOST_REQUIRE( pending.count( ml65 ) );
      BOOST_CHECK_EQUAL( pending.at( ml65 ), effective );
   }
   generate_block();
   BOOST_CHECK( db.get_global_properties().pq_state.pending_canaries.count( ml65 ) );  // kept in the block
   BOOST_CHECK( disabled_schemes().count( ml65 ) == 0 );

   // A second claim before the effect does not move it
   claim( ml65, alice_id );
   BOOST_CHECK_EQUAL( db.get_global_properties().pq_state.pending_canaries.at( ml65 ), effective );

   while( db.head_block_num() + 1 < effective )
      generate_block();
   BOOST_CHECK( disabled_schemes().count( ml65 ) == 0 );
   generate_block();
   BOOST_CHECK_EQUAL( db.head_block_num(), effective );
   BOOST_CHECK( disabled_schemes().count( ml65 ) );
   BOOST_CHECK( db.get_global_properties().pq_state.fallen_canaries.count( ml65 ) );
   BOOST_CHECK( db.get_global_properties().pq_state.pending_canaries.empty() );

   // Committee parameters without the scheme do not re-enable it
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.pending_parameters = p.parameters;
      p.pending_parameters->extensions.value.pq_options.reset();
   } );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( !db.get_global_properties().pending_parameters.valid() );
   BOOST_CHECK( disabled_schemes().count( ml65 ) );

   // Further claims of a fallen canary change nothing
   claim( ml65, alice_id );
   BOOST_CHECK( !claim_recorded( ml65 ) );
   BOOST_CHECK( db.get_global_properties().pq_state.pending_canaries.empty() );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( canary_claim_reverted_with_block )
{ try {
   ACTORS( (alice) )
   pass_pq1();
   claim( ml65, alice_id );
   generate_block();
   BOOST_CHECK( db.get_global_properties().pq_state.pending_canaries.count( ml65 ) );
   db.pop_block();
   db.clear_pending();
   BOOST_CHECK( db.get_global_properties().pq_state.pending_canaries.empty() );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( second_family_canary_freezes_value )
{ try {
   ACTORS( (alice)(bob) )
   fund( alice, asset( 1000000 ) );
   pass_pq1();

   claim( ml65, alice_id );
   claim( slh_s, alice_id );
   generate_blocks( pq_canary_delay_blocks + 1 );
   BOOST_REQUIRE( disabled_schemes().count( ml65 ) && disabled_schemes().count( slh_s ) );

   // Value-moving operations, also inside proposals, are frozen
   transfer_operation t;
   t.from = alice_id;
   t.to = bob_id;
   t.amount = asset( 10 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( t ), fc::exception );

   proposal_create_operation p;
   p.fee_paying_account = alice_id;
   p.proposed_ops.emplace_back( t );
   p.expiration_time = db.head_block_time() + fc::days( 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( p ), fc::exception );

   // Other operations still work
   account_update_operation u;
   u.account = alice_id;
   u.new_options = alice.options;
   u.new_options->memo_key = public_key_type( generate_private_key( "alice-memo2" ).get_public_key() );
   push_unsigned( u );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( secp256k1_canary_emergency_sunset )
{ try {
   ACTORS( (alice)(bob) )
   fund( alice, asset( 1000000 ) );
   pass_pq1();

   claim( pq_canary_secp256k1, alice_id );
   generate_block();
   BOOST_CHECK( !db.get_global_properties().pq_state.ecdsa_sunset() );

   // v1 transactions work until the effect
   transfer_operation t;
   t.from = alice_id;
   t.to = bob_id;
   t.amount = asset( 10 );
   {
      signed_transaction v1;
      v1.operations.push_back( t );
      for( auto& o : v1.operations ) db.current_fee_schedule().set_fee( o );
      graphene::chain::test::set_expiration( db, v1 );
      v1.sign( alice_private_key, db.get_chain_id() );
      PUSH_TX( db, v1 );
   }

   generate_blocks( pq_canary_delay_blocks );
   BOOST_REQUIRE( db.get_global_properties().pq_state.ecdsa_sunset() );
   BOOST_CHECK( disabled_schemes().empty() );   // no post-quantum scheme is affected

   // v1 transactions and ECDSA entries of v2 transactions are rejected, even unchecked
   signed_transaction v1;
   v1.operations.push_back( t );
   for( auto& o : v1.operations ) db.current_fee_schedule().set_fee( o );
   graphene::chain::test::set_expiration( db, v1 );
   v1.sign( alice_private_key, db.get_chain_id() );
   GRAPHENE_REQUIRE_THROW( PUSH_TX( db, v1, ~0 ), fc::exception );

   signed_transaction v2;
   v2.operations.push_back( t );
   for( auto& o : v2.operations ) db.current_fee_schedule().set_fee( o );
   graphene::chain::test::set_expiration( db, v2 );
   v2.v2_signatures.emplace_back( alice_private_key.sign_compact( v2_sig_digest( v2, db.get_chain_id() ) ) );
   GRAPHENE_REQUIRE_THROW( PUSH_TX( db, v2, ~0 ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( fast_path_classification )
{ try {
   chain_parameters cur;
   const uint8_t ml87 = static_cast<uint8_t>( fc::pq::scheme::ml_dsa_87 );
   auto op_for = []( const chain_parameters& p ) {
      committee_member_update_global_parameters_operation o;
      o.new_parameters = p;
      return vector<operation>{ o };
   };

   // No options in force: default options plus lattice ids qualify
   chain_parameters p = cur;
   p.extensions.value.pq_options = pq_chain_options();
   BOOST_CHECK( !is_pq_fast_path_disable( cur, op_for( p ) ) );   // adds nothing
   p.extensions.value.pq_options->disabled_pq_schemes = { ml65 };
   BOOST_CHECK( is_pq_fast_path_disable( cur, op_for( p ) ) );
   p.extensions.value.pq_options->max_pq_signatures_per_trx = 8;  // another change
   BOOST_CHECK( !is_pq_fast_path_disable( cur, op_for( p ) ) );

   // Options in force
   cur.extensions.value.pq_options = pq_chain_options();
   cur.extensions.value.pq_options->disabled_pq_schemes = { ml65 };
   p = cur;
   p.extensions.value.pq_options->disabled_pq_schemes = { ml65, ml87 };
   BOOST_CHECK( is_pq_fast_path_disable( cur, op_for( p ) ) );
   p.extensions.value.pq_options->disabled_pq_schemes = { ml87 };          // re-enables ml65
   BOOST_CHECK( !is_pq_fast_path_disable( cur, op_for( p ) ) );
   p.extensions.value.pq_options->disabled_pq_schemes = { ml65, slh_s };   // hash-based
   BOOST_CHECK( !is_pq_fast_path_disable( cur, op_for( p ) ) );
   p.extensions.value.pq_options->disabled_pq_schemes = { ml65, ml87 };
   p.maximum_transaction_size += 1;                                         // another change
   BOOST_CHECK( !is_pq_fast_path_disable( cur, op_for( p ) ) );
   p = cur;
   p.extensions.value.pq_options->disabled_pq_schemes = { ml65, ml87 };
   auto two = op_for( p );
   two.push_back( two.front() );
   BOOST_CHECK( !is_pq_fast_path_disable( cur, two ) );                     // more than one operation
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( fast_path_lattice_disable )
{ try {
   ACTORS( (alice) )
   fund( alice, asset( 10000000 ) );
   pass_pq1();
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.committee_proposal_review_period = 7 * 24 * 3600;
      p.parameters.maximum_proposal_lifetime = 30 * 24 * 3600;
   } );
   generate_block();

   const uint8_t ml87 = static_cast<uint8_t>( fc::pq::scheme::ml_dsa_87 );
   const uint32_t day = pq_fast_path_review_period;

   // Below 24 h, or anything but a pure lattice disable, needs the normal review period
   GRAPHENE_REQUIRE_THROW( propose_parameters( with_disabled( { ml65 } ), day - 1, alice_id ), fc::exception );
   chain_parameters other = with_disabled( { ml65 } );
   other.maximum_transaction_size += 1;
   GRAPHENE_REQUIRE_THROW( propose_parameters( other, day, alice_id ), fc::exception );
   GRAPHENE_REQUIRE_THROW( propose_parameters( with_disabled( { slh_s } ), day, alice_id ), fc::exception );

   // Fast path with the approvals of all witnesses and committee members: executes after 24 h
   const proposal_id_type fast = propose_parameters( with_disabled( { ml65 } ), day, alice_id );
   BOOST_CHECK( fast( db ).pq_fast_path );
   flat_set<account_id_type> all;
   for( const auto& w : db.get_global_properties().active_witnesses )
      all.insert( w( db ).witness_account );
   for( const auto& c : db.get_global_properties().active_committee_members )
      all.insert( c( db ).committee_member_account );
   all.insert( GRAPHENE_COMMITTEE_ACCOUNT );
   approve( fast, all );
   BOOST_CHECK( has_pq_fast_path_approvals( db, fast( db ) ) );
   const auto fast_expiration = fast( db ).expiration_time;
   generate_blocks( fast_expiration );
   generate_block();
   BOOST_CHECK( db.find( fast ) == nullptr );
   BOOST_REQUIRE( db.get_global_properties().pending_parameters.valid() );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( disabled_schemes().count( ml65 ) );

   // Approved only by the committee account itself: no 2/3 of the individual members and
   // witnesses, so the normal review period applies
   const proposal_id_type slow = propose_parameters( with_disabled( { ml87 } ), day, alice_id );
   BOOST_CHECK( slow( db ).pq_fast_path );
   approve( slow, { GRAPHENE_COMMITTEE_ACCOUNT } );
   BOOST_CHECK( !has_pq_fast_path_approvals( db, slow( db ) ) );
   const auto review_time = *slow( db ).review_period_time;
   generate_blocks( slow( db ).expiration_time );
   generate_block();
   BOOST_REQUIRE( db.find( slow ) != nullptr );
   BOOST_CHECK( !slow( db ).pq_fast_path );
   BOOST_CHECK( slow( db ).expiration_time == review_time + 7 * 24 * 3600 );
   generate_blocks( slow( db ).expiration_time );
   generate_block();
   BOOST_CHECK( db.find( slow ) == nullptr );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( disabled_schemes().count( ml87 ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
