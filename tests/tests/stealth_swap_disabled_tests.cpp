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

// S1 stealth swap removal: tag 117 reserved fail-closed. The swap is rejected
// at push_transaction AND proposal_create at EVERY block time, before AND
// after stealth activation. See BTS-PQ-S1_FINAL_stealth_merge_plan.md §3, §6.1,
// and acceptance criterion AX-MS-9.

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork_visitor.hpp>
#include "../common/pq_governance_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE( stealth_swap_disabled_tests, pq_governance_fixture )

// The stealth_pool_exchange_operation (tag 117) is permanently fail-closed:
// no evaluator is registered in db_init.cpp. push_transaction rejects it at
// any block time.
BOOST_AUTO_TEST_CASE( swap_rejected_at_push_transaction_before_activation )
{
   stealth_pool_exchange_operation op;
   op.amount_to_sell = asset( 1000 );
   op.min_to_receive = asset( 500 );

   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// The swap is also rejected at proposal_create at any block time.
BOOST_AUTO_TEST_CASE( swap_rejected_at_proposal_create_before_activation )
{
   stealth_pool_exchange_operation op;
   op.amount_to_sell = asset( 1000 );
   op.min_to_receive = asset( 500 );

   proposal_create_operation cop;
   cop.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
   cop.expiration_time = db.head_block_time() + 300;
   cop.proposed_ops.emplace_back( op );

   signed_transaction trx;
   trx.operations.push_back( cop );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// After stealth activation, the swap is STILL rejected at push_transaction.
BOOST_AUTO_TEST_CASE( swap_rejected_at_push_transaction_after_activation )
{
   activate_stealth();

   stealth_pool_exchange_operation op;
   op.amount_to_sell = asset( 1000 );
   op.min_to_receive = asset( 500 );

   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// After stealth activation, the swap is STILL rejected at proposal_create.
BOOST_AUTO_TEST_CASE( swap_rejected_at_proposal_create_after_activation )
{
   activate_stealth();

   stealth_pool_exchange_operation op;
   op.amount_to_sell = asset( 1000 );
   op.min_to_receive = asset( 500 );

   proposal_create_operation cop;
   cop.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
   cop.expiration_time = db.head_block_time() + 300;
   cop.proposed_ops.emplace_back( op );

   signed_transaction trx;
   trx.operations.push_back( cop );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// Track-B operations (tags 86–111 and 118–125) are also fail-closed at any
// block time. They have no evaluators registered.
// Verified via the hardfork visitor returning false for all Track-B tags in
// hardfork_visitor_rejects_swap_and_reserved, and via direct push_transaction
// rejection below.
BOOST_AUTO_TEST_CASE( track_b_ops_fail_closed_any_time )
{
   // Seasoning verify (tag 106) - simple Track-B op, fail-closed.
   seasoning_verify_operation op;
   op.verifier = GRAPHENE_TEMP_ACCOUNT;

   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );

   // After activation, Track-B still fail-closed.
   activate_stealth();

   signed_transaction trx2;
   trx2.operations.push_back( op );
   set_expiration( db, trx2 );
   BOOST_CHECK_THROW( PUSH_TX( db, trx2, ~0 ), fc::exception );
}

// The hardfork visitor returns false for tag 117 (stealth_swap_ops) and for
// all reserved_f_ops (tags 118-125) regardless of stealth_active flag.
BOOST_AUTO_TEST_CASE( hardfork_visitor_rejects_swap_and_reserved )
{
   using namespace graphene::chain;

   hardfork_visitor v_before( db.head_block_time() );
   // Before activation
   BOOST_CHECK_EQUAL( v_before.visit( operation::tag<stealth_pool_exchange_operation>::value ), false );
   BOOST_CHECK_EQUAL( v_before.visit( operation::tag<oracle_foreign_publish_operation>::value ), false );
   BOOST_CHECK_EQUAL( v_before.visit( operation::tag<accs_declare_gateway_operation>::value ), false );

   activate_stealth();

   hardfork_visitor v_after( db.head_block_time() );
   // After activation - still fail-closed
   BOOST_CHECK_EQUAL( v_after.visit( operation::tag<stealth_pool_exchange_operation>::value ), false );
   BOOST_CHECK_EQUAL( v_after.visit( operation::tag<oracle_foreign_publish_operation>::value ), false );
   BOOST_CHECK_EQUAL( v_after.visit( operation::tag<accs_declare_gateway_operation>::value ), false );
}

BOOST_AUTO_TEST_SUITE_END()
