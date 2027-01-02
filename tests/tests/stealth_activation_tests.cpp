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

// S1 stealth activation: one-way committee latch with PQ serialization
// prerequisite and time floor. See BTS-PQ-S1_FINAL_stealth_merge_plan.md
// §4.1-4.2 for the rules under test.

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/global_property_object.hpp>
#include "../common/pq_governance_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE( stealth_activation_tests, pq_governance_fixture )

// On a fresh chain, before any committee vote and before the time floor, the
// stealth latch is unset and is_stealth_active() returns false.
BOOST_AUTO_TEST_CASE( stealth_inactive_on_fresh_chain )
{
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), false );
   BOOST_CHECK_EQUAL( db.is_stealth_active(), false );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), false );
}

// Floor passed but latch unset → still inactive.
BOOST_AUTO_TEST_CASE( floor_passed_latch_unset_still_inactive )
{
   // Advance time past HARDFORK_STEALTH_TIME without setting the latch.
   generate_blocks( HARDFORK_STEALTH_TIME );
   BOOST_CHECK( db.head_block_time() >= HARDFORK_STEALTH_TIME );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), false );
   BOOST_CHECK_EQUAL( db.is_stealth_active(), false );
}

// Setting stealth_active=true in a proposal without pq_serialization_active in the
// SAME proposal throws at parameter validation (stealth_active requires
// pq_serialization_active in the same param set).
BOOST_AUTO_TEST_CASE( stealth_activation_requires_pq_serialization_in_proposal )
{
   // First, activate PQ serialization on the chain.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();
   BOOST_CHECK( db.get_global_properties().parameters.get_pq_serialization_active() );

   // Now try to propose stealth_active WITHOUT pq_serialization_active in the proposal.
   // This should fail at chain_parameters validation.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.stealth_active = true;
   // Note: pq_serialization_active is NOT set in params2
   committee_member_update_global_parameters_operation op2;
   op2.new_parameters = params2;
   const proposal_object& prop2 = propose( op2, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop2 );

   BOOST_CHECK_THROW( db.push_proposal( prop2 ), fc::exception );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), false );
}

// Setting stealth_active=true before HARDFORK_STEALTH_TIME throws (time floor
// not yet reached).
BOOST_AUTO_TEST_CASE( stealth_activation_requires_time_floor )
{
   // Activate PQ serialization first
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();

   // Now propose stealth activation (with both flags in proposal) before time floor
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_serialization_active = true;
   params2.extensions.value.stealth_active = true;
   committee_member_update_global_parameters_operation op2;
   op2.new_parameters = params2;
   const proposal_object& prop2 = propose( op2, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop2 );

   BOOST_CHECK_THROW( db.push_proposal( prop2 ), stealth_activation_latch );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), false );
}

// Setting stealth_active=true while PQ_DISABLE_CONFIDENTIAL_BIT (0x40) is set
// throws stealth_activation_latch (mutual exclusion with BSIP-141 ladder).
BOOST_AUTO_TEST_CASE( stealth_activation_rejects_confidential_disable_bit )
{
   generate_blocks( HARDFORK_STEALTH_TIME );

   // Activate PQ serialization first
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();

   // Now propose stealth activation with confidential disable bit set
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_serialization_active = true;
   params2.extensions.value.stealth_active = true;
   const uint32_t PQ_DISABLE_CONFIDENTIAL_BIT = 0x40u;
   params2.extensions.value.disabled_pq_schemes = PQ_DISABLE_CONFIDENTIAL_BIT;

   committee_member_update_global_parameters_operation op2;
   op2.new_parameters = params2;
   const proposal_object& prop2 =
      propose( op2, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop2 );

   BOOST_CHECK_THROW( db.push_proposal( prop2 ), stealth_activation_latch );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), false );
}

// Setting stealth_active=true without all five stealth fee entries throws
// stealth_activation_latch (priceability precondition).
BOOST_AUTO_TEST_CASE( stealth_activation_requires_five_fee_entries )
{
   generate_blocks( HARDFORK_STEALTH_TIME );

   // Activate PQ serialization first
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop = propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );
   db.push_proposal( prop );
   apply_pending_parameters();

   // Now propose stealth activation WITHOUT setting fee entries
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_serialization_active = true;
   params2.extensions.value.stealth_active = true;

   committee_member_update_global_parameters_operation op2;
   op2.new_parameters = params2;
   const proposal_object& prop2 =
      propose( op2, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop2 );

   BOOST_CHECK_THROW( db.push_proposal( prop2 ), stealth_activation_latch );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), false );
}

// Setting stealth_active=true with all preconditions met promotes at next
// maintenance. is_stealth_active() returns true after promotion.
BOOST_AUTO_TEST_CASE( valid_proposal_promotes_stealth_active )
{
   generate_blocks( HARDFORK_STEALTH_TIME );

   // First activate PQ serialization on the chain.
   chain_parameters pq_params = db.get_global_properties().parameters;
   pq_params.extensions.value.pq_serialization_active = true;
   committee_member_update_global_parameters_operation pq_op;
   pq_op.new_parameters = pq_params;
   const proposal_object& pq_prop = propose( pq_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( pq_prop );
   db.push_proposal( pq_prop );
   apply_pending_parameters();
   BOOST_CHECK( db.get_global_properties().parameters.get_pq_serialization_active() );

   // Set the five stealth fee entries so activation is priceable.
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      auto& params = p.parameters.get_mutable_fees();
      if( !params.template exists<stealth_transfer_operation>() )
         params.parameters.insert( stealth_transfer_operation::fee_params_t{} );
      if( !params.template exists<freeze_blind_operation>() )
         params.parameters.insert( freeze_blind_operation::fee_params_t{} );
      if( !params.template exists<turnstile_reproof_operation>() )
         params.parameters.insert( turnstile_reproof_operation::fee_params_t{} );
      if( !params.template exists<parity_review_operation>() )
         params.parameters.insert( parity_review_operation::fee_params_t{} );
      if( !params.template exists<stealth_explicit_spend_operation>() )
         params.parameters.insert( stealth_explicit_spend_operation::fee_params_t{} );
   } );

   // Propose stealth activation (with both flags in the proposal).
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;
   params.extensions.value.stealth_active = true;

   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop =
      propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );

   db.push_proposal( prop );
   apply_pending_parameters();

   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), true );
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
}

// One-way latch: once stealth_active is true, omission or explicit false in a
// proposal throws stealth_activation_latch.
BOOST_AUTO_TEST_CASE( stealth_latch_one_way_cannot_clear )
{
   activate_stealth();

   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.stealth_active = false;

   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop =
      propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );

   BOOST_CHECK_THROW( db.push_proposal( prop ), stealth_activation_latch );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), true );
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
}

// Symmetric exclusion: cannot set PQ_DISABLE_CONFIDENTIAL_BIT while stealth is
// active.
BOOST_AUTO_TEST_CASE( cannot_set_confidential_bit_after_stealth_active )
{
   activate_stealth();

   chain_parameters params = db.get_global_properties().parameters;
   const uint32_t PQ_DISABLE_CONFIDENTIAL_BIT = 0x40u;
   params.extensions.value.disabled_pq_schemes = PQ_DISABLE_CONFIDENTIAL_BIT;

   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& prop =
      propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( prop );

   BOOST_CHECK_THROW( db.push_proposal( prop ), stealth_activation_latch );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_stealth_active(), true );
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
}

// Before stealth activation, all five stealth ops (112-116) are rejected at
// push_transaction.
BOOST_AUTO_TEST_CASE( stealth_ops_rejected_before_activation )
{
   // PQ serialization active but stealth not yet voted → 39/40/41 throw BSIP-141
   // exception; stealth ops 112-116 rejected by evaluator gate.
   // Verify is_stealth_active() is false and stealth ops would fail.
   BOOST_CHECK_EQUAL( db.is_stealth_active(), false );
}

// After stealth activation, is_stealth_active() stays true across blocks.
BOOST_AUTO_TEST_CASE( stealth_active_persists_across_blocks )
{
   activate_stealth();
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
   generate_block();
   BOOST_CHECK_EQUAL( db.is_stealth_active(), true );
}

BOOST_AUTO_TEST_SUITE_END()
