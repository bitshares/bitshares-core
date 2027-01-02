//------------------------------------------------------------------------------
// G4 governance invariant tests.
//
// Covers pending-state evaluation, one-way latches, monotonic carry-forward,
// approved scheme floor (tag 0), emergency sunset bounds, confidential disable
// timestamping, protected profile exit-window floor, and migration deadlines.
//------------------------------------------------------------------------------

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include "../common/pq_governance_fixture.hpp"
#include <graphene/chain/hardfork.hpp>

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

constexpr uint32_t PQ_SECONDS_PER_DAY = 86400u;

const chain_parameters& effective_params( database& db )
{
   const auto& props = db.get_global_properties();
   return props.pending_parameters ? *props.pending_parameters : props.parameters;
}

struct governance_fixture : pq_governance_fixture
{
   uint32_t now() const
   {
      return db.head_block_time().sec_since_epoch();
   }

   uint32_t maintenance_interval() const
   {
      return db.get_global_properties().parameters.maintenance_interval;
   }

   bool get_pq_emergency_sunset() const
   {
      return effective_params( db ).get_pq_emergency_sunset();
   }

   uint32_t get_disabled_pq_schemes() const
   {
      return effective_params( db ).get_disabled_pq_schemes();
   }

   uint32_t get_pq_authority_deadline() const
   {
      return effective_params( db ).get_pq_authority_deadline();
   }

   const proposal_object& propose_params( const chain_parameters& params )
   {
      committee_member_update_global_parameters_operation op;
      op.new_parameters = params;
      return propose( op, GRAPHENE_TEMP_ACCOUNT, PQ_GOV_TIMEOUT, PQ_GOV_REVIEW_PERIOD );
   }

   const proposal_object& propose_params_with_pq( const chain_parameters& params )
   {
      committee_member_update_global_parameters_operation op;
      op.new_parameters = params;
      return propose_with_pq_signature( op );
   }

   void push_approved( const proposal_object& prop, bool pq = false )
   {
      approve_proposal( prop, pq );
      db.push_proposal( prop );
   }

   void push_approved_pq( const proposal_object& prop )
   {
      approve_proposal( prop, true );
      db.push_proposal( prop );
   }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE( governance_invariant_tests, governance_fixture )

//------------------------------------------------------------------------------
// Invariant 1: PQ emergency sunset latch is one-way and bounded.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_emergency_sunset_latch_cannot_be_cleared )
{
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   params.extensions.value.pq_authority_deadline = now() + maintenance_interval() / 2;

   const proposal_object& set_true_prop = propose_params( params );
   push_approved( set_true_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );
   BOOST_CHECK_EQUAL( get_pq_authority_deadline(), *params.extensions.value.pq_authority_deadline );

   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_emergency_sunset = false;

   const proposal_object& set_false_prop = propose_params_with_pq( params2 );
   approve_proposal( set_false_prop, true );
   BOOST_CHECK_THROW( db.push_proposal( set_false_prop ), pq_emergency_sunset_latch );

   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );
   BOOST_CHECK_EQUAL( get_pq_authority_deadline(), *params.extensions.value.pq_authority_deadline );
}

BOOST_AUTO_TEST_CASE( emergency_sunset_requires_bounded_explicit_deadline )
{
   // Missing deadline: proposal is constructed, but evaluation rejects it.
   chain_parameters missing = db.get_global_properties().parameters;
   missing.extensions.value.pq_emergency_sunset = true;
   const proposal_object& missing_prop = propose_params( missing );
   approve_proposal( missing_prop );
   BOOST_CHECK_THROW( db.push_proposal( missing_prop ), pq_emergency_sunset_latch );
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), false );

   // Explicit zero is rejected by chain_parameters::validate().
   chain_parameters zero = db.get_global_properties().parameters;
   zero.extensions.value.pq_emergency_sunset = true;
   zero.extensions.value.pq_authority_deadline = 0;
   BOOST_CHECK_THROW( propose_params( zero ), fc::exception );

   // Past deadline is rejected by the evaluator.
   chain_parameters past = db.get_global_properties().parameters;
   past.extensions.value.pq_emergency_sunset = true;
   past.extensions.value.pq_authority_deadline = now() - 1;
   const proposal_object& past_prop = propose_params( past );
   approve_proposal( past_prop );
   BOOST_CHECK_THROW( db.push_proposal( past_prop ), fc::exception );
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), false );

   // Unbounded deadline beyond the next maintenance interval is rejected.
   chain_parameters unbounded = db.get_global_properties().parameters;
   unbounded.extensions.value.pq_emergency_sunset = true;
   unbounded.extensions.value.pq_authority_deadline =
      now() + maintenance_interval() + 10;
   const proposal_object& unbounded_prop = propose_params( unbounded );
   approve_proposal( unbounded_prop );
   BOOST_CHECK_THROW( db.push_proposal( unbounded_prop ), fc::exception );
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), false );

   // Valid bounded deadline succeeds.
   chain_parameters valid = db.get_global_properties().parameters;
   valid.extensions.value.pq_emergency_sunset = true;
   valid.extensions.value.pq_authority_deadline = now() + maintenance_interval();
   const proposal_object& valid_prop = propose_params( valid );
   push_approved( valid_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );
   BOOST_CHECK_EQUAL( get_pq_authority_deadline(), *valid.extensions.value.pq_authority_deadline );
}

//------------------------------------------------------------------------------
// Invariant 2 / F3: approved scheme floor is tag 0 only; bits and masks checked.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_disable_approved_scheme_or_unknown_bits )
{
   // Direct validate: tag 0 rejected, unknown bits rejected, reserved bits accepted.
   chain_parameters bad = db.get_global_properties().parameters;
   bad.extensions.value.disabled_pq_schemes = 0x01;
   BOOST_CHECK_THROW( bad.validate(), fc::exception );

   chain_parameters unknown = db.get_global_properties().parameters;
   unknown.extensions.value.disabled_pq_schemes = 0x80;
   BOOST_CHECK_THROW( unknown.validate(), fc::exception );

   chain_parameters reserved = db.get_global_properties().parameters;
   reserved.extensions.value.disabled_pq_schemes = 0x02;
   BOOST_CHECK_NO_THROW( reserved.validate() );

   // Validator rejects a proposal carrying tag 0 before evaluation.
   chain_parameters tag0 = db.get_global_properties().parameters;
   tag0.extensions.value.disabled_pq_schemes = 0x01;
   BOOST_CHECK_THROW( propose_params( tag0 ), fc::exception );

   // Cumulative mask check also rejects tag 0 present in existing state even
   // when the replacement proposal omits the field.
   db.modify( db.get_global_properties(), []( global_property_object& p )
   {
      p.parameters.extensions.value.disabled_pq_schemes = 0x01;
   } );
   chain_parameters omitted = db.get_global_properties().parameters;
   omitted.extensions.value.disabled_pq_schemes.reset();
   const proposal_object& omitted_prop = propose_params( omitted );
   approve_proposal( omitted_prop );
   BOOST_CHECK_THROW( db.push_proposal( omitted_prop ), pq_all_schemes_disabled );
}

BOOST_AUTO_TEST_CASE( reserved_scheme_disable_is_cumulative )
{
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.disabled_pq_schemes = 0x02; // tag 1 reserved
   const proposal_object& p1 = propose_params( params );
   push_approved( p1 );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x02u );

   // Explicit new value adds tag 2 and keeps tag 1.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.disabled_pq_schemes = 0x06;
   const proposal_object& p2 = propose_params( params2 );
   push_approved( p2 );
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x06u );

   // Attempt to clear tag 1 is rejected as non-monotonic.
   chain_parameters params3 = db.get_global_properties().parameters;
   params3.extensions.value.disabled_pq_schemes = 0x04;
   const proposal_object& p3 = propose_params( params3 );
   approve_proposal( p3 );
   BOOST_CHECK_THROW( db.push_proposal( p3 ), fc::exception );

   // Omission preserves the cumulative mask.
   apply_pending_parameters();
   chain_parameters params4 = db.get_global_properties().parameters;
   params4.extensions.value.disabled_pq_schemes.reset();
   const proposal_object& p4 = propose_params( params4 );
   push_approved( p4 );
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x06u );
}

//------------------------------------------------------------------------------
// Invariant 3: disabled scheme with funds stranding is rejected.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_disable_pq_scheme_stranding_funds )
{
   auto priv_key = generate_private_key( "g4-strand-owner" );
   const account_object& alice = create_account( "g4-strand-owner", priv_key.get_public_key() );

   db.modify( alice, []( account_object& a )
   {
      a.owner.key_auths.clear();
      a.owner.address_auths.clear();
      a.owner.account_auths.clear();
      a.owner.pq_key_auths.value.clear();
      a.owner.pq_key_auths.value[
         graphene::protocol::pq_public_key_type( 2, std::vector<char>( 33, 0x03 ) ) ] = 1;
      a.owner.set_weight_threshold( 1 );
   } );

   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.disabled_pq_schemes = 0x04; // tag 2
   const proposal_object& p1 = propose_params( params );
   approve_proposal( p1 );
   BOOST_CHECK_THROW( db.push_proposal( p1 ), pq_scheme_disable_would_strand_funds );
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x00u );

   // Moving the account off tag 2 lets the disable succeed.
   db.modify( alice, []( account_object& a )
   {
      a.owner.pq_key_auths.value.clear();
      a.owner.pq_key_auths.value[
         graphene::protocol::pq_public_key_type( 1, std::vector<char>() ) ] = 1;
   } );
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.disabled_pq_schemes = 0x04;
   const proposal_object& p2 = propose_params( params2 );
   push_approved( p2 );
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x04u );
}

//------------------------------------------------------------------------------
// Pending-state race and carry-forward behavior.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pending_parameters_block_latch_erasure_and_preserve_fields )
{
   chain_parameters first = db.get_global_properties().parameters;
   first.extensions.value.pq_serialization_active = true;
   first.extensions.value.pq_migration_percent = 1234;
   first.extensions.value.pq_exit_window_seconds = 400u * PQ_SECONDS_PER_DAY;
   const proposal_object& p1 = propose_params( first );
   push_approved( p1 );

   BOOST_REQUIRE( db.get_global_properties().pending_parameters.valid() );
   BOOST_CHECK_EQUAL( db.get_global_properties().pending_parameters->get_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( db.get_global_properties().pending_parameters->get_pq_migration_percent(), 1234u );

   // A replacement proposal built from still-active parameters omits the
   // pending serialization latch and must be rejected.
   chain_parameters second = db.get_global_properties().parameters;
   second.extensions.value.pq_serialization_active.reset();
   const proposal_object& p2 = propose_params( second );
   approve_proposal( p2 );
   BOOST_CHECK_THROW( db.push_proposal( p2 ), pq_serialization_latch );

   BOOST_CHECK_EQUAL( db.get_global_properties().pending_parameters->get_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( db.get_global_properties().pending_parameters->get_pq_migration_percent(), 1234u );
   BOOST_CHECK_EQUAL( db.get_global_properties().pending_parameters->get_pq_exit_window_seconds(),
                      400u * PQ_SECONDS_PER_DAY );

   // Replacement carrying the latch explicitly may omit the mutable fields;
   // do_apply carries them forward from the effective (pending) state.
   chain_parameters third = db.get_global_properties().parameters;
   third.extensions.value.pq_serialization_active = true;
   third.extensions.value.pq_migration_percent.reset();
   third.extensions.value.pq_exit_window_seconds.reset();
   const proposal_object& p3 = propose_params( third );
   push_approved( p3 );

   const chain_parameters& pending = *db.get_global_properties().pending_parameters;
   BOOST_CHECK_EQUAL( pending.get_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( pending.get_pq_migration_percent(), 1234u );
   BOOST_CHECK_EQUAL( pending.get_pq_exit_window_seconds(), 400u * PQ_SECONDS_PER_DAY );
}

BOOST_AUTO_TEST_CASE( active_latches_and_monotonic_fields_carry_forward )
{
   chain_parameters first = db.get_global_properties().parameters;
   first.extensions.value.pq_serialization_active = true;
   first.extensions.value.pq_protected_profile_active = true;
   first.extensions.value.disabled_pq_schemes = 0x02;
   first.extensions.value.pq_authority_deadline =
      now() + 2u * 365u * PQ_SECONDS_PER_DAY + 1000u;
   first.extensions.value.pq_witness_deadline =
      now() + 182u * PQ_SECONDS_PER_DAY + 1000u;
   first.extensions.value.pq_migration_percent = 2500;
   first.extensions.value.pq_exit_window_seconds = 400u * PQ_SECONDS_PER_DAY;
   const proposal_object& p1 = propose_params( first );
   push_approved( p1 );
   apply_pending_parameters();

   const chain_parameters baseline = db.get_global_properties().parameters;
   BOOST_REQUIRE_EQUAL( baseline.get_pq_serialization_active(), true );
   BOOST_REQUIRE_EQUAL( baseline.get_pq_protected_profile_active(), true );
   BOOST_REQUIRE_EQUAL( baseline.get_disabled_pq_schemes(), 0x02u );

   // Fresh proposal explicitly preserves latches, omits all other PQ fields.
   chain_parameters second = db.get_global_properties().parameters;
   second.extensions.value.pq_serialization_active = true;
   second.extensions.value.pq_protected_profile_active = true;
   second.extensions.value.disabled_pq_schemes.reset();
   second.extensions.value.pq_authority_deadline.reset();
   second.extensions.value.pq_witness_deadline.reset();
   second.extensions.value.pq_migration_percent.reset();
   second.extensions.value.pq_exit_window_seconds.reset();
   const proposal_object& p2 = propose_params( second );
   push_approved( p2 );

   const chain_parameters& pending = *db.get_global_properties().pending_parameters;
   BOOST_CHECK_EQUAL( pending.get_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( pending.get_pq_protected_profile_active(), true );
   BOOST_CHECK_EQUAL( pending.get_disabled_pq_schemes(), 0x02u );
   BOOST_CHECK_EQUAL( pending.get_pq_authority_deadline(),
                      *baseline.extensions.value.pq_authority_deadline );
   BOOST_CHECK_EQUAL( pending.get_pq_witness_deadline(),
                      *baseline.extensions.value.pq_witness_deadline );
   BOOST_CHECK_EQUAL( pending.get_pq_migration_percent(), 2500u );
   BOOST_CHECK_EQUAL( pending.get_pq_exit_window_seconds(), 400u * PQ_SECONDS_PER_DAY );

   // Clearing protected profile latch is rejected.
   chain_parameters third = db.get_global_properties().parameters;
   third.extensions.value.pq_serialization_active = true;
   third.extensions.value.pq_protected_profile_active = false;
   const proposal_object& p3 = propose_params( third );
   approve_proposal( p3 );
   BOOST_CHECK_THROW( db.push_proposal( p3 ), fc::exception );

   // Committee cannot stamp activation block num.
   chain_parameters fourth = db.get_global_properties().parameters;
   fourth.extensions.value.pq_serialization_active = true;
   fourth.extensions.value.pq_protected_profile_active = true;
   fourth.extensions.value.pq_activation_block_num = 99;
   const proposal_object& p4 = propose_params( fourth );
   approve_proposal( p4 );
   BOOST_CHECK_THROW( db.push_proposal( p4 ), fc::exception );
}

BOOST_AUTO_TEST_CASE( exit_window_cannot_be_lowered_under_protected_profile )
{
   chain_parameters first = db.get_global_properties().parameters;
   first.extensions.value.pq_protected_profile_active = true;
   first.extensions.value.pq_exit_window_seconds = 400u * PQ_SECONDS_PER_DAY;
   const proposal_object& p1 = propose_params( first );
   push_approved( p1 );
   apply_pending_parameters();

   chain_parameters lower = db.get_global_properties().parameters;
   lower.extensions.value.pq_exit_window_seconds = 365u * PQ_SECONDS_PER_DAY;
   const proposal_object& p2 = propose_params( lower );
   approve_proposal( p2 );
   BOOST_CHECK_THROW( db.push_proposal( p2 ), fc::exception );

   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0u );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_exit_window_seconds(),
                      400u * PQ_SECONDS_PER_DAY );
}

BOOST_AUTO_TEST_CASE( confidential_disable_stamps_time_and_cannot_be_cleared )
{
   const uint32_t before = now();
   chain_parameters first = db.get_global_properties().parameters;
   first.extensions.value.disabled_pq_schemes = 0x40;
   const proposal_object& p1 = propose_params( first );
   push_approved( p1 );

   const chain_parameters& pending = *db.get_global_properties().pending_parameters;
   BOOST_CHECK_EQUAL( pending.get_disabled_pq_schemes(), 0x40u );
   BOOST_CHECK( pending.get_pq_confidential_disabled_time() >= before );
   BOOST_CHECK_NE( pending.get_pq_confidential_disabled_time(), 0u );

   const uint32_t stamped = pending.get_pq_confidential_disabled_time();

   // Cannot alter the stamped timestamp.
   chain_parameters altered = db.get_global_properties().parameters;
   altered.extensions.value.pq_confidential_disabled_time = stamped + 1;
   const proposal_object& p2 = propose_params( altered );
   approve_proposal( p2 );
   BOOST_CHECK_THROW( db.push_proposal( p2 ), fc::exception );

   // Omission preserves both the mask and timestamp.
   chain_parameters omitted = db.get_global_properties().parameters;
   const proposal_object& p3 = propose_params( omitted );
   push_approved( p3 );
   const chain_parameters& pending3 = *db.get_global_properties().pending_parameters;
   BOOST_CHECK_EQUAL( pending3.get_disabled_pq_schemes(), 0x40u );
   BOOST_CHECK_EQUAL( pending3.get_pq_confidential_disabled_time(), stamped );

   // Explicit attempt to clear the mask is rejected as non-monotonic.
   chain_parameters cleared = db.get_global_properties().parameters;
   cleared.extensions.value.disabled_pq_schemes = 0x00;
   const proposal_object& p4 = propose_params( cleared );
   approve_proposal( p4 );
   BOOST_CHECK_THROW( db.push_proposal( p4 ), fc::exception );
}

BOOST_AUTO_TEST_CASE( witness_and_authority_deadline_bounds )
{
   // Recorded activation time anchors deadline floors.
   db.modify( db.get_global_properties(), [this]( global_property_object& p )
   {
      p.pq_activation_time = db.head_block_time().sec_since_epoch();
   } );

   chain_parameters too_early_witness = db.get_global_properties().parameters;
   too_early_witness.extensions.value.pq_witness_deadline =
      now() + 182u * PQ_SECONDS_PER_DAY - 1u;
   const proposal_object& pw1 = propose_params( too_early_witness );
   approve_proposal( pw1 );
   BOOST_CHECK_THROW( db.push_proposal( pw1 ), fc::exception );

   chain_parameters valid_witness = db.get_global_properties().parameters;
   valid_witness.extensions.value.pq_witness_deadline =
      now() + 182u * PQ_SECONDS_PER_DAY;
   const proposal_object& pw2 = propose_params( valid_witness );
   push_approved( pw2 );
   BOOST_CHECK_EQUAL( effective_params( db ).get_pq_witness_deadline(),
                      now() + 182u * PQ_SECONDS_PER_DAY );

   // Omission preserves the witness deadline.
   chain_parameters omitted = db.get_global_properties().parameters;
   const proposal_object& pw3 = propose_params( omitted );
   push_approved( pw3 );
   BOOST_CHECK_EQUAL( effective_params( db ).get_pq_witness_deadline(),
                      now() + 182u * PQ_SECONDS_PER_DAY );

   chain_parameters too_early_authority = db.get_global_properties().parameters;
   too_early_authority.extensions.value.pq_authority_deadline =
      now() + 2u * 365u * PQ_SECONDS_PER_DAY - 1u;
   const proposal_object& pa1 = propose_params( too_early_authority );
   approve_proposal( pa1 );
   BOOST_CHECK_THROW( db.push_proposal( pa1 ), fc::exception );

   chain_parameters valid_authority = db.get_global_properties().parameters;
   valid_authority.extensions.value.pq_authority_deadline =
      now() + 2u * 365u * PQ_SECONDS_PER_DAY;
   const proposal_object& pa2 = propose_params( valid_authority );
   push_approved( pa2 );
   BOOST_CHECK_EQUAL( effective_params( db ).get_pq_authority_deadline(),
                      now() + 2u * 365u * PQ_SECONDS_PER_DAY );
}

//------------------------------------------------------------------------------
// Invariant 4: after sunset or emergency, deadline cannot be extended/cleared.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_extend_or_clear_deadline_after_sunset )
{
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   const uint32_t deadline = now() + maintenance_interval() / 2;
   params.extensions.value.pq_authority_deadline = deadline;
   const proposal_object& set_sunset_prop = propose_params_with_pq( params );
   push_approved_pq( set_sunset_prop );
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );

   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_authority_deadline = deadline + 1;
   const proposal_object& extend_prop = propose_params_with_pq( params2 );
   approve_proposal( extend_prop, true );
   BOOST_CHECK_THROW( db.push_proposal( extend_prop ), pq_ecdsa_reenable_prohibited );

   chain_parameters params3 = db.get_global_properties().parameters;
   params3.extensions.value.pq_authority_deadline = 0;
   // validate() rejects explicit zero with emergency active at proposal creation.
   BOOST_CHECK_THROW( propose_params_with_pq( params3 ), fc::exception );

   BOOST_CHECK_EQUAL( get_pq_authority_deadline(), deadline );
}

BOOST_AUTO_TEST_SUITE_END()
