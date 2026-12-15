/*
 * Copyright (c) 2026 BitShares PQC Build Space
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

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/proposal_object.hpp>
#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE( activation_tests, database_fixture )

// The pq_serialization_active chain parameter is a one-way latch: once true it
// can never be cleared. committee_member_update_global_parameters_evaluator
// enforces this in do_evaluate, but only when the operation runs as a proposed
// transaction (_is_proposed_trx == true), i.e. through push_proposal.
BOOST_AUTO_TEST_CASE( committee_cannot_clear_serialization_latch )
{
   // 1. Propose to set pq_serialization_active = true.
   committee_member_update_global_parameters_operation set_true_op;
   set_true_op.new_parameters = db.get_global_properties().parameters;
   set_true_op.new_parameters.extensions.value.pq_serialization_active = true;

   const proposal_object& set_true_proposal =
      propose( set_true_op, GRAPHENE_TEMP_ACCOUNT, 300, 60 );

   // Authorize the proposal with the committee and execute it directly so the
   // inner operation runs with _is_proposed_trx == true.
   {
      proposal_update_operation puo;
      puo.proposal = set_true_proposal.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      puo.active_approvals_to_add = {
         get_account( "init0" ).get_id(),
         get_account( "init1" ).get_id(),
         get_account( "init2" ).get_id(),
         get_account( "init3" ).get_id(),
         get_account( "init4" ).get_id(),
         get_account( "init5" ).get_id(),
         get_account( "init6" ).get_id(),
         get_account( "init7" ).get_id()
      };
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   // Execute the proposal directly. The evaluator sets the latch to true.
   db.push_proposal( set_true_proposal );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), true );

   // 2. Propose to clear pq_serialization_active back to false.
   committee_member_update_global_parameters_operation set_false_op;
   set_false_op.new_parameters = db.get_global_properties().parameters;
   set_false_op.new_parameters.extensions.value.pq_serialization_active = false;

   const proposal_object& set_false_proposal =
      propose( set_false_op, GRAPHENE_TEMP_ACCOUNT, 300, 60 );

   {
      proposal_update_operation puo;
      puo.proposal = set_false_proposal.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      puo.active_approvals_to_add = {
         get_account( "init0" ).get_id(),
         get_account( "init1" ).get_id(),
         get_account( "init2" ).get_id(),
         get_account( "init3" ).get_id(),
         get_account( "init4" ).get_id(),
         get_account( "init5" ).get_id(),
         get_account( "init6" ).get_id(),
         get_account( "init7" ).get_id()
      };
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   // 3. Attempting to clear the latch must throw pq_serialization_latch.
   BOOST_CHECK_THROW( db.push_proposal( set_false_proposal ), pq_serialization_latch );

   // 4. The latch remains true.
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), true );
}

// Before the PQ activation floor, the chain serves legacy format. The
// serialization latch has not been set, so pq_serialization_active is unset
// and the chain stays in legacy format.
BOOST_AUTO_TEST_CASE( unset_parameter_before_floor_stays_legacy )
{
   // Set head block time before the PQ activation floor
   generate_blocks( fc::time_point_sec( HARDFORK_BTS_PQ_1_TIME - 1 ) );
   BOOST_CHECK( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );

   // Before the floor, with the latch unset, chain serves legacy format
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), false );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), false );
}

// Blocks served before the activation floor use legacy format. Even though
// is_pq_serialization_active() falls back to the time floor, blocks generated
// before HARDFORK_BTS_PQ_1_TIME are legacy.
BOOST_AUTO_TEST_CASE( activation_window_block_serves_legacy_before_latch )
{
   // Set head block time before the PQ activation floor
   generate_blocks( fc::time_point_sec( HARDFORK_BTS_PQ_1_TIME - 1 ) );
   BOOST_CHECK( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );

   // Before the floor, PQ serialization is not active: blocks serve legacy format
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), false );

   // Generate a block at the pre-floor time; it must be legacy format
   generate_block();
   BOOST_CHECK( db.head_block_time() <= HARDFORK_BTS_PQ_1_TIME );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), false );
}

// Emergency sunset explicitly forces PQ serialization active even when the
// serialization latch has not been set. A mismatch between the sunset flag
// and the latch is resolved in favor of PQ (explicit override).
BOOST_AUTO_TEST_CASE( mismatched_fingerprint_is_explicit )
{
   // pq_serialization_active latch is NOT set; emergency sunset IS set
   committee_member_update_global_parameters_operation op;
   op.new_parameters = db.get_global_properties().parameters;
   op.new_parameters.extensions.value.pq_emergency_sunset = true;
   const proposal_object& proposal =
      propose( op, GRAPHENE_TEMP_ACCOUNT, 300, 60 );

   {
      proposal_update_operation puo;
      puo.proposal = proposal.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      puo.active_approvals_to_add = {
         get_account( "init0" ).get_id(), get_account( "init1" ).get_id(),
         get_account( "init2" ).get_id(), get_account( "init3" ).get_id(),
         get_account( "init4" ).get_id(), get_account( "init5" ).get_id(),
         get_account( "init6" ).get_id(), get_account( "init7" ).get_id()
      };
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }
   db.push_proposal( proposal );

   // Emergency sunset forces PQ serialization active even though the latch
   // is not set. This explicit override means a format mismatch (sunset on,
   // latch off) is resolved to PQ.
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_emergency_sunset(), true );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), false );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), true );
}

BOOST_AUTO_TEST_SUITE_END()
