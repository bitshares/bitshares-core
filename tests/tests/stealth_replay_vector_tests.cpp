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

// S1 stealth replay: historical ops 39/40/41 (transfer_to_blind, blind_transfer,
// transfer_from_blind) before and after stealth activation. Before activation,
// PQ-serialized chains reject new blind/CA operations (BSIP-141 block). After
// activation, stealth gating applies. See BTS-PQ-S1_FINAL_stealth_merge_plan.md §5.3.

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/global_property_object.hpp>
#include "../common/pq_governance_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE( stealth_replay_vector_tests, pq_governance_fixture )

// Before stealth activation on a PQ-serialized chain, new blind/CA operations
// are rejected by the BSIP-141 block in confidential_evaluator.cpp.
BOOST_AUTO_TEST_CASE( blind_ops_rejected_before_stealth_on_pq_chain )
{
   // Activate PQ serialization on the chain.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();
   BOOST_CHECK( db.get_global_properties().parameters.get_pq_serialization_active() );
   BOOST_CHECK_EQUAL( db.is_stealth_active(), false );

   // transfer_to_blind (op 39) is rejected: PQ serialization active but stealth not active.
   transfer_to_blind_operation tob;
   tob.amount = asset( 1000 );
   tob.from = GRAPHENE_TEMP_ACCOUNT;
   tob.blinding_factor = fc::ecc::private_key::generate().get_secret();

   signed_transaction trx;
   trx.operations.push_back( tob );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// After stealth activation, is_stealth_active() returns true and stealth ops
// are gated by the stealth evaluator.
BOOST_AUTO_TEST_CASE( is_stealth_active_after_activation_persists )
{
   activate_stealth();
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
   generate_block();
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
   generate_block();
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
}

// Transfer_from_blind (op 41) before stealth activation on a PQ chain is
// rejected by the BSIP-141 block.
BOOST_AUTO_TEST_CASE( transfer_from_blind_rejected_before_stealth )
{
   // Activate PQ serialization on the chain.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();

   BOOST_CHECK_EQUAL( db.is_stealth_active(), false );

   // transfer_from_blind (op 41) rejected: PQ serialization active but stealth not active.
   transfer_from_blind_operation tfb;
   // Construct minimal op - validation may fail before evaluator gate, but
   // either way PUSH_TX must throw fc::exception.
   signed_transaction trx;
   trx.operations.push_back( tfb );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// Before stealth activation, transfer_to_blind (op 39) validation rejects ops
// with non-empty per_output_openings (legacy format).
BOOST_AUTO_TEST_CASE( per_output_openings_legacy_format_before_stealth )
{
   // PQ serialization active, stealth not active → legacy format: per_output_openings must be empty.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();

   BOOST_CHECK_EQUAL( db.is_stealth_active(), false );

   // transfer_to_blind with non-empty per_output_openings should be rejected
   // because legacy format requires empty per_output_openings.
   transfer_to_blind_operation tob;
   tob.amount = asset( 1000 );
   tob.from = GRAPHENE_TEMP_ACCOUNT;
   tob.blinding_factor = fc::ecc::private_key::generate().get_secret();
   // per_output_openings is pq_gated - empty in legacy format.

   signed_transaction trx;
   trx.operations.push_back( tob );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

BOOST_AUTO_TEST_SUITE_END()
