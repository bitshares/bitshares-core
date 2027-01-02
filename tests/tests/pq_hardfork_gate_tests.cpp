/*
 * Copyright (c) 2026 BitShares PQC Build Space
 * The MIT License
 *
 * BTS-PQ-1 R2-CB-01: the three operations introduced by the PQ hard fork must
 * be accepted only after HARDFORK_BTS_PQ_1_TIME. Before the fork a node that
 * understood the operation would produce blocks that pre-fork nodes cannot
 * deserialize (unknown operation tag), splitting the network. Both entry paths
 * need the gate: the operation evaluator, and proposal_create_evaluator, which
 * runs proposal_operation_hardfork_visitor over every proposed operation.
 *
 * The operations under test:
 *   tag 78  unblind_to_pq_account_operation  (BSIP-141 exit window)
 *   tag 79  account_migrate_pq_operation     (BSIP-137/138 migration)
 *   tag 80  recovery_commitment_operation    (BSIP-150 protected profile)
 */

#include <boost/test/unit_test.hpp>

#include <fc/exception/exception.hpp>

#include <graphene/protocol/account.hpp>
#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/confidential.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/proposal_object.hpp>
#include "../common/database_fixture.hpp"

#include <string>

using namespace graphene::chain;
using namespace graphene::chain::test;
using namespace graphene::protocol;

namespace {

// Substring emitted by every fork gate added for R2-CB-01, on both the
// transaction path (evaluators) and the proposal path (visitor).
const char* const PQ_FORK_GATE_MESSAGE = "is not enabled before the BTS-PQ-1 hardfork";

bool has_gate_message( const fc::exception& e )
{
   return e.to_detail_string().find( PQ_FORK_GATE_MESSAGE ) != std::string::npos;
}

/// Push the transaction, then report whether the PQ fork gate rejected it.
bool push_hits_fork_gate( database& d, signed_transaction& trx )
{
   try
   {
      PUSH_TX( d, trx, ~0 );
   }
   catch( const fc::exception& e )
   {
      return has_gate_message( e );
   }
   return false;
}

/// Push the transaction, then report whether it failed for a reason other than
/// the PQ fork gate (proving the gate no longer applies).
bool push_misses_fork_gate( database& d, signed_transaction& trx )
{
   try
   {
      PUSH_TX( d, trx, ~0 );
   }
   catch( const fc::exception& e )
   {
      return !has_gate_message( e );
   }
   return false;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE( pq_hardfork_gate_tests, database_fixture )

// account_migrate_pq (tag 79) is rejected before the fork, on the transaction
// path.
BOOST_AUTO_TEST_CASE( account_migrate_pq_rejected_before_fork )
{
   BOOST_REQUIRE( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );

   account_migrate_pq_operation op;
   op.account = get_account( "init0" ).get_id();
   op.active  = authority( 1, init_account_pub_key, 1 );

   trx.operations.clear();
   trx.operations.push_back( op );
   db.current_fee_schedule().set_fee( trx.operations.back() );
   trx.validate();
   set_expiration( db, trx );

   BOOST_CHECK( push_hits_fork_gate( db, trx ) );
   trx.clear();
}

// unblind_to_pq_account (tag 78) is rejected before the fork.
BOOST_AUTO_TEST_CASE( unblind_to_pq_account_rejected_before_fork )
{
   BOOST_REQUIRE( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );

   unblind_to_pq_account_operation op;
   op.amount.asset_id = asset_id_type();
   op.amount.amount   = 1000;
   op.fee.asset_id    = asset_id_type();
   op.to              = get_account( "init1" ).get_id();

   // Valid opening: commitment must equal blind(blinding_factor, amount) so
   // that validate()'s verify_sum passes before the fork gate is reached.
   auto bf = fc::sha256::hash( "test-unblind-blinding-factor" );
   op.blinding_factor = bf;
   blind_input in;
   in.commitment = fc::ecc::blind( bf, 1000 );
   in.owner = authority( 1, init_account_pub_key, 1 );
   op.inputs.push_back( in );

   trx.operations.clear();
   trx.operations.push_back( op );
   db.current_fee_schedule().set_fee( trx.operations.back() );
   trx.validate();
   set_expiration( db, trx );

   BOOST_CHECK( push_hits_fork_gate( db, trx ) );
   trx.clear();
}

// recovery_commitment (tag 80) is rejected before the fork, ahead of its
// protected-profile parameter check.
BOOST_AUTO_TEST_CASE( recovery_commitment_rejected_before_fork )
{
   BOOST_REQUIRE( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );

   recovery_commitment_operation op;
   op.account    = get_account( "init2" ).get_id();
   op.commitment = fc::sha256::hash( std::string( "pq-gate-test-recovery" ) );
   op.expiration = db.head_block_time() + fc::days( 1 );

   trx.operations.clear();
   trx.operations.push_back( op );
   db.current_fee_schedule().set_fee( trx.operations.back() );
   trx.validate();
   set_expiration( db, trx );

   BOOST_CHECK( push_hits_fork_gate( db, trx ) );
   trx.clear();
}

// A proposal must not smuggle a pre-fork PQ operation past the evaluator gate.
// proposal_create_evaluator runs proposal_operation_hardfork_visitor over every
// proposed operation.
BOOST_AUTO_TEST_CASE( proposal_cannot_carry_pq_operation_before_fork )
{
   BOOST_REQUIRE( db.head_block_time() < HARDFORK_BTS_PQ_1_TIME );

   account_migrate_pq_operation op;
   op.account = get_account( "init0" ).get_id();
   op.active  = authority( 1, init_account_pub_key, 1 );

   bool gate_rejected_proposal = false;
   try
   {
      propose( op, GRAPHENE_TEMP_ACCOUNT, 1209600 + 300, 1209600 );
   }
   catch( const fc::exception& e )
   {
      gate_rejected_proposal = has_gate_message( e );
   }
   BOOST_CHECK( gate_rejected_proposal );
}

// The gate is a time gate, not a permanent rejection: past the fork the same
// operation reaches the next check (here, the protected-profile parameter for
// recovery_commitment).
BOOST_AUTO_TEST_CASE( recovery_commitment_reaches_next_check_after_fork )
{
   generate_blocks( HARDFORK_BTS_PQ_1_TIME + 10 );
   BOOST_REQUIRE( HARDFORK_BTS_PQ_1_PASSED( db.head_block_time() ) );

   // GOV-2: the fork gate is governance-latch-based, not time-based. Enable
   // the latch so the recovery_commitment passes the fork gate and reaches
   // do_evaluate, where it must be rejected as Fork 2 scope (not a
   // fee-taking no-op).
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
   });

   recovery_commitment_operation op;
   op.account    = get_account( "init2" ).get_id();
   op.commitment = fc::sha256::hash( std::string( "pq-gate-test-post-fork" ) );
   op.expiration = db.head_block_time() + fc::days( 1 );

   trx.operations.clear();
   trx.operations.push_back( op );
   db.current_fee_schedule().set_fee( trx.operations.back() );
   trx.validate();
   set_expiration( db, trx );

   BOOST_CHECK( push_misses_fork_gate( db, trx ) );
   trx.clear();
}

//------------------------------------------------------------------------------
// GOV-11: Chain parameter validation bounds
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( gov11_chain_parameters_rejects_out_of_bounds_pq_fee )
{
   chain_parameters params;

   // pq_signature_data_fee > 100000 must be rejected
   params.extensions.value.pq_signature_data_fee = 100001;
   BOOST_CHECK_THROW( params.validate(), fc::exception );

   // pq_signature_data_fee == 100000 must be accepted
   params.extensions.value.pq_signature_data_fee = 100000;
   BOOST_CHECK_NO_THROW( params.validate() );
}

BOOST_AUTO_TEST_CASE( gov11_chain_parameters_rejects_out_of_bounds_max_sig_data_size )
{
   chain_parameters params;

   // maximum_signature_data_size between 1 and 4659 must be rejected
   params.extensions.value.maximum_signature_data_size = 1;
   BOOST_CHECK_THROW( params.validate(), fc::exception );

   params.extensions.value.maximum_signature_data_size = 4659;
   BOOST_CHECK_THROW( params.validate(), fc::exception );

   // maximum_signature_data_size == 0 (unlimited) must be accepted
   params.extensions.value.maximum_signature_data_size = 0;
   BOOST_CHECK_NO_THROW( params.validate() );

   // maximum_signature_data_size == 4660 (one ML-DSA-87 sig) must be accepted
   params.extensions.value.maximum_signature_data_size = 4660;
   BOOST_CHECK_NO_THROW( params.validate() );

   // maximum_signature_data_size above 4660 must be accepted
   params.extensions.value.maximum_signature_data_size = 100000;
   BOOST_CHECK_NO_THROW( params.validate() );
}

BOOST_AUTO_TEST_CASE( gov11_chain_parameters_rejects_out_of_bounds_exit_window )
{
   chain_parameters params;

   // pq_exit_window_seconds < 365 days must be rejected
   params.extensions.value.pq_exit_window_seconds = 365u * 86400u - 1;
   BOOST_CHECK_THROW( params.validate(), fc::exception );

   // pq_exit_window_seconds == 365 days must be accepted
   params.extensions.value.pq_exit_window_seconds = 365u * 86400u;
   BOOST_CHECK_NO_THROW( params.validate() );
}

BOOST_AUTO_TEST_CASE( gov11_chain_parameters_rejects_out_of_bounds_migration_percent )
{
   chain_parameters params;

   // pq_migration_percent > 10000 (100%) must be rejected
   params.extensions.value.pq_migration_percent = 10001;
   BOOST_CHECK_THROW( params.validate(), fc::exception );

   // pq_migration_percent == 10000 must be accepted
   params.extensions.value.pq_migration_percent = 10000;
   BOOST_CHECK_NO_THROW( params.validate() );
}

//------------------------------------------------------------------------------
// GOV-11: Default fee_params_t exist for ops 78/79/80
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( gov11_fee_params_exist_for_pq_ops_78_79_80 )
{
   const auto& fs = fee_schedule::get_default();

   // Op 78: unblind_to_pq_account_operation
   BOOST_CHECK( fs.exists<unblind_to_pq_account_operation>() );

   // Op 79: account_migrate_pq_operation
   BOOST_CHECK( fs.exists<account_migrate_pq_operation>() );

   // Op 80: recovery_commitment_operation
   BOOST_CHECK( fs.exists<recovery_commitment_operation>() );
}

//------------------------------------------------------------------------------
// GOV-11: Governance cannot clear the PQ serialization latch once set
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( gov11_pq_serialization_latch_one_way )
{
   // Enable PQ serialization
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
   });

   // Try to clear it via committee parameter update
   committee_member_update_global_parameters_operation update_op;
   update_op.new_parameters = db.get_global_properties().parameters;
   update_op.new_parameters.extensions.value.pq_serialization_active = false;

   signed_transaction trx;
   trx.operations.push_back( update_op );
   set_expiration( db, trx );

   BOOST_CHECK_THROW(
      db.push_transaction( trx, database::skip_nothing ),
      fc::exception );
   trx.clear();
}

BOOST_AUTO_TEST_SUITE_END()
