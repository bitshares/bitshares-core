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

BOOST_AUTO_TEST_SUITE_END()
