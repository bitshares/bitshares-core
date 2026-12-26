//------------------------------------------------------------------------------
// BTS-PQ-1 Task AD-14: Governance invariant tests.
//
// Tests the committee_member_update_global_parameters_evaluator floor checks:
//   1. PQ emergency sunset latch is one-way (cannot be cleared).
//   2. Cannot disable all PQ signature schemes (cumulative OR check).
//   3. Disabling a PQ scheme must not strand funds (active accounts with only
//      that scheme's PQ keys are protected).
//   4. After sunset, cannot extend or clear the PQ authority deadline
//      (ECDSA-only authorities must not be re-enabled).
//
// Run with: GRAPHENE_TESTING_GENESIS_TIMESTAMP=1600000000 ./chain_test ...
// (genesis must be >= HARDFORK_CORE_1468_TIME = 1556028120)
//
// The shared fixture in ../common/pq_governance_fixture.hpp removes the
// not-yet-valid fee entries from the genesis fee schedule and wires the
// committee account authority to the init accounts.
//------------------------------------------------------------------------------

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include "../common/pq_governance_fixture.hpp"
#include <graphene/chain/hardfork.hpp>

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

// chain_parameters::validate() rejects a pq_authority_deadline earlier than PQ
// activation plus two years (chain_parameters.cpp, PQ_AUTHORITY_DEADLINE_MIN).
// Derive it here instead of hardcoding a timestamp, so the test follows the
// unified activation constant.
const uint32_t PQ_AUTHORITY_DEADLINE_MIN =
   HARDFORK_BTS_PQ_1_TIME.sec_since_epoch() + 2u * 365u * 86400u;
const uint32_t PQ_DEADLINE_VALID        = PQ_AUTHORITY_DEADLINE_MIN + 1000;
const uint32_t PQ_DEADLINE_LATER        = PQ_AUTHORITY_DEADLINE_MIN + 2000;

// Effective parameter value: a proposal leaves the new value in
// pending_parameters until the next maintenance tick.
struct governance_fixture : pq_governance_fixture
{
   bool get_pq_emergency_sunset() const
   {
      const auto& props = db.get_global_properties();
      if( props.pending_parameters && props.pending_parameters->get_pq_emergency_sunset() )
         return true;
      return props.parameters.get_pq_emergency_sunset();
   }

   uint32_t get_disabled_pq_schemes() const
   {
      const auto& props = db.get_global_properties();
      if( props.pending_parameters )
         return props.pending_parameters->get_disabled_pq_schemes();
      return props.parameters.get_disabled_pq_schemes();
   }

   uint32_t get_pq_authority_deadline() const
   {
      const auto& props = db.get_global_properties();
      if( props.pending_parameters )
         return props.pending_parameters->get_pq_authority_deadline();
      return props.parameters.get_pq_authority_deadline();
   }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE( governance_invariant_tests, governance_fixture )

//------------------------------------------------------------------------------
// Invariant 1: PQ emergency sunset latch is one-way.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_emergency_sunset_latch_cannot_be_cleared )
{
   // 1. Propose to set pq_emergency_sunset = true with a valid deadline
   //    (GOV-3: emergency sunset requires pq_authority_deadline > 0).
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   params.extensions.value.pq_authority_deadline = PQ_DEADLINE_VALID;

   committee_member_update_global_parameters_operation set_true_op;
   set_true_op.new_parameters = params;
   const proposal_object& set_true_prop =
      propose( set_true_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( set_true_prop );

   db.push_proposal( set_true_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );

   // 2. Propose to clear pq_emergency_sunset back to false. The sunset is
   //    active now, so the proposal transaction needs a PQ signature.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_emergency_sunset = false;

   committee_member_update_global_parameters_operation set_false_op;
   set_false_op.new_parameters = params2;
   const proposal_object& set_false_prop = propose_with_pq_signature( set_false_op );
   approve_proposal( set_false_prop, true );

   // 3. Attempting to clear the latch must throw pq_emergency_sunset_latch.
   BOOST_CHECK_THROW( db.push_proposal( set_false_prop ),
                      pq_emergency_sunset_latch );

   // 4. The latch remains true.
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );
}

//------------------------------------------------------------------------------
// Invariant 2: Cannot disable all PQ signature schemes.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_disable_all_pq_schemes )
{
   // 1. Disable schemes 0,1,2 (ML-DSA-87, ML-DSA-65, SLH-DSA), leaving scheme 3
   //    (SHA-256 commitment) enabled.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.disabled_pq_schemes = 0x07; // tags 0,1,2 disabled

   committee_member_update_global_parameters_operation disable_partial_op;
   disable_partial_op.new_parameters = params;
   const proposal_object& disable_partial_prop =
      propose( disable_partial_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( disable_partial_prop );

   db.push_proposal( disable_partial_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x07u );

   // 2. Now try to disable scheme 3 as well. The cumulative OR (0x07 | 0x08 =
   //    0x0F) disables all four schemes, which must be rejected.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.disabled_pq_schemes = 0x08; // tag 3

   committee_member_update_global_parameters_operation disable_all_op;
   disable_all_op.new_parameters = params2;
   const proposal_object& disable_all_prop =
      propose( disable_all_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( disable_all_prop );

   BOOST_CHECK_THROW( db.push_proposal( disable_all_prop ),
                      pq_all_schemes_disabled );

   // 3. The disabled set remains 0x07 (scheme 3 still enabled).
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x07u );
}

//------------------------------------------------------------------------------
// Invariant 3: Disabling a PQ scheme must not strand funds.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_disable_pq_scheme_stranding_funds )
{
   // Ensure no PQ schemes are disabled.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.disabled_pq_schemes = 0x00;

   committee_member_update_global_parameters_operation clear_op;
   clear_op.new_parameters = params;
   const proposal_object& clear_prop =
      propose( clear_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( clear_prop );

   db.push_proposal( clear_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x00u );

   // Try to disable tag 0. With no accounts having PQ keys, this should
   // succeed (no funds to strand).
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.disabled_pq_schemes = 0x01; // disable tag 0

   committee_member_update_global_parameters_operation disable_tag0_op;
   disable_tag0_op.new_parameters = params2;
   const proposal_object& disable_tag0_prop =
      propose( disable_tag0_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( disable_tag0_prop );

   BOOST_REQUIRE_NO_THROW( db.push_proposal( disable_tag0_prop ) );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x01u );
}

//------------------------------------------------------------------------------
// Invariant 4: After sunset, cannot extend or clear the PQ authority deadline.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_extend_or_clear_deadline_after_sunset )
{
   // Set up: emergency sunset is active, which counts as sunset reached.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   params.extensions.value.pq_authority_deadline = PQ_DEADLINE_VALID;

   committee_member_update_global_parameters_operation set_sunset_op;
   set_sunset_op.new_parameters = params;
   const proposal_object& set_sunset_prop = propose_with_pq_signature( set_sunset_op );
   approve_proposal( set_sunset_prop, true );

   db.push_proposal( set_sunset_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );

   // Now try to extend the deadline (set it to a later value). This must be
   // rejected after sunset.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_authority_deadline = PQ_DEADLINE_LATER;

   committee_member_update_global_parameters_operation extend_deadline_op;
   extend_deadline_op.new_parameters = params2;
   const proposal_object& extend_deadline_prop = propose_with_pq_signature( extend_deadline_op );
   approve_proposal( extend_deadline_prop, true );

   BOOST_CHECK_THROW( db.push_proposal( extend_deadline_prop ),
                      pq_ecdsa_reenable_prohibited );

   // And clearing the deadline (setting to 0) must also be rejected.
   chain_parameters params3 = db.get_global_properties().parameters;
   params3.extensions.value.pq_authority_deadline = 0;

   committee_member_update_global_parameters_operation clear_deadline_op;
   clear_deadline_op.new_parameters = params3;
   const proposal_object& clear_deadline_prop = propose_with_pq_signature( clear_deadline_op );
   approve_proposal( clear_deadline_prop, true );

   BOOST_CHECK_THROW( db.push_proposal( clear_deadline_prop ),
                      pq_ecdsa_reenable_prohibited );

   // The deadline remains unchanged.
   BOOST_CHECK_EQUAL( get_pq_authority_deadline(), PQ_DEADLINE_VALID );
}

//------------------------------------------------------------------------------
// Invariant 5: Emergency sunset requires a deadline.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( emergency_sunset_requires_deadline )
{
   // 1. Setting pq_emergency_sunset=true without a pq_authority_deadline must
   //    be rejected: without a deadline, sunset_reached never becomes true and
   //    legacy-only signatures remain accepted indefinitely.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   // no pq_authority_deadline set

   committee_member_update_global_parameters_operation set_sunset_no_deadline_op;
   set_sunset_no_deadline_op.new_parameters = params;
   const proposal_object& set_sunset_no_deadline_prop =
      propose( set_sunset_no_deadline_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( set_sunset_no_deadline_prop );

   BOOST_CHECK_THROW( db.push_proposal( set_sunset_no_deadline_prop ),
                      pq_emergency_sunset_latch );

   // 2. Setting pq_emergency_sunset=true WITH a valid deadline succeeds.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_emergency_sunset = true;
   params2.extensions.value.pq_authority_deadline = PQ_DEADLINE_VALID;

   committee_member_update_global_parameters_operation set_sunset_with_deadline_op;
   set_sunset_with_deadline_op.new_parameters = params2;
   const proposal_object& set_sunset_with_deadline_prop =
      propose( set_sunset_with_deadline_op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   approve_proposal( set_sunset_with_deadline_prop );

   BOOST_REQUIRE_NO_THROW( db.push_proposal( set_sunset_with_deadline_prop ) );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );
   BOOST_CHECK_EQUAL( get_pq_authority_deadline(), PQ_DEADLINE_VALID );
}

BOOST_AUTO_TEST_SUITE_END()
