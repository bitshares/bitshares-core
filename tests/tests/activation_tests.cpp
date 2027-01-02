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

// BTS-PQ-1 activation behaviour: the serialization latch, the time floor and
// the emergency sunset override. See BSIP-147 (canonical encoding) and
// BSIP-141 (confidential-op deprecation) for the rules under test.

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include "../common/pq_governance_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE( activation_tests, pq_governance_fixture )

// The pq_serialization_active chain parameter is a one-way latch: once true it
// can never be cleared. committee_member_update_global_parameters_evaluator
// enforces this in do_evaluate, and only for operations that run as part of a
// proposal (push_proposal), which is what this test exercises.
BOOST_AUTO_TEST_CASE( committee_cannot_clear_serialization_latch )
{
   // 1. Propose pq_serialization_active = true.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_serialization_active = true;

   committee_member_update_global_parameters_operation set_true_op;
   set_true_op.new_parameters = params;
   const proposal_object& set_true_prop =
      propose( set_true_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( set_true_prop );

   db.push_proposal( set_true_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), true );

   // 2. Propose to clear the latch. Constructing the operation is legal; the
   //    evaluator rejects it when the proposal executes.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_serialization_active = false;

   committee_member_update_global_parameters_operation set_false_op;
   set_false_op.new_parameters = params2;
   const proposal_object& set_false_prop =
      propose( set_false_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( set_false_prop );

   // 3. Clearing the latch must throw pq_serialization_latch.
   BOOST_CHECK_THROW( db.push_proposal( set_false_prop ), pq_serialization_latch );

   // 4. The latch is still true and PQ serialization is still active.
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), true );
}

// Before the PQ activation floor, with the latch unset and no sunset, the chain
// serves legacy format.
BOOST_AUTO_TEST_CASE( unset_parameter_before_floor_stays_legacy )
{
   BOOST_CHECK( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), false );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_emergency_sunset(), false );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), false );
   BOOST_CHECK( db.serialization_format_for_block( db.head_block_num() + 1 )
                == fc::raw::pq_format::legacy );
}

// A block produced before the floor, while the latch is unset, is legacy format.
BOOST_AUTO_TEST_CASE( activation_window_block_serves_legacy_before_latch )
{
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), false );

   generate_block();

   BOOST_CHECK( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), false );
   BOOST_CHECK( db.serialization_format_for_block( db.head_block_num() )
                == fc::raw::pq_format::legacy );
}

// Emergency sunset forces PQ serialization active even though the serialization
// latch is unset. When the two disagree the chain resolves to PQ.
BOOST_AUTO_TEST_CASE( mismatched_fingerprint_is_explicit )
{
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   params.extensions.value.pq_authority_deadline =
      db.head_block_time().sec_since_epoch() + params.maintenance_interval / 2;

   committee_member_update_global_parameters_operation op;
   op.new_parameters = params;
   const proposal_object& proposal =
      propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( proposal );

   db.push_proposal( proposal );
   apply_pending_parameters();

   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_emergency_sunset(), true );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_serialization_active(), false );
   BOOST_CHECK_EQUAL( db.is_pq_serialization_active(), true );

   // Serialization format for future blocks depends on pq_activation_block_num
   // being stamped by db_block.cpp (G3 dependency). With emergency sunset active,
   // is_pq_serialization_active() returns true; the block-format serving path is
   // G3's responsibility once activation height is recorded.
}

BOOST_AUTO_TEST_SUITE_END()
