/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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

#include <boost/test/unit_test.hpp>

#include <algorithm>

#include <fc/crypto/elliptic.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/proposal_object.hpp>

#include <graphene/db/simple_index.hpp>

#include <fc/crypto/digest.hpp>
#include "../common/database_fixture.hpp"

using namespace graphene::chain;

BOOST_FIXTURE_TEST_SUITE( confidential_tests, database_fixture )
BOOST_AUTO_TEST_CASE( confidential_test )
{ try {
   ACTORS( (dan)(nathan) )
   const asset_object& core = asset_id_type()(db);

   transfer(account_id_type()(db), dan, core.amount(1000000));

   transfer_to_blind_operation to_blind;
   to_blind.amount = core.amount(1000);
   to_blind.from   = dan.id;

   auto owner1_key = fc::ecc::private_key::generate();
   auto owner1_pub = owner1_key.get_public_key();
   auto owner2_key = fc::ecc::private_key::generate();
   auto owner2_pub = owner2_key.get_public_key();
  
   blind_output out1, out2;
   out1.owner = authority( 1, public_key_type(owner1_pub), 1 );
   out2.owner = authority( 1, public_key_type(owner2_pub), 1 );


   auto InB1  = fc::sha256::hash("InB1");
   auto InB2  = fc::sha256::hash("InB2");
   auto nonce1 = fc::sha256::hash("nonce");
   auto nonce2 = fc::sha256::hash("nonce2");

   out1.commitment  = fc::ecc::blind(InB1,250);
   out1.range_proof = fc::ecc::range_proof_sign( 0, out1.commitment, InB1, nonce1, 0, 0, 250 );

   out2.commitment = fc::ecc::blind(InB2,750);
   out2.range_proof = fc::ecc::range_proof_sign( 0, out2.commitment, InB1, nonce2, 0, 0, 750 );

   to_blind.blinding_factor = fc::ecc::blind_sum( {InB1,InB2}, 2 );
   to_blind.outputs = {out2,out1};

   trx.operations = {to_blind};
   sign( trx,  dan_private_key  );
   PUSH_TX(db, trx);
   trx.clear_signatures();

   BOOST_TEST_MESSAGE( "Transfering from blind to blind with change address" );
   auto Out3B  = fc::sha256::hash("Out3B");
   auto Out4B  = fc::ecc::blind_sum( {InB2,Out3B}, 1 ); // add InB2 - Out3b
   blind_output out3, out4;
   out3.commitment = fc::ecc::blind(Out3B,300);
   out3.range_proof = fc::ecc::range_proof_sign( 0, out3.commitment, InB1, nonce1, 0, 0, 300 );
   out4.commitment = fc::ecc::blind(Out4B,750-300-10);
   out4.range_proof = fc::ecc::range_proof_sign( 0, out3.commitment, InB1, nonce1, 0, 0, 750-300-10 );


   blind_transfer_operation blind_tr;
   blind_tr.fee = core.amount(10);
   blind_tr.inputs.push_back( {out2.commitment, out2.owner} );
   blind_tr.outputs = {out3,out4};
   // Outputs must be sorted by commitment id (enforced by validate()).
   std::sort( blind_tr.outputs.begin(), blind_tr.outputs.end(),
              []( const blind_output& l, const blind_output& r )
              { return l.commitment < r.commitment; } );
   blind_tr.validate();
   trx.operations = {blind_tr};
   sign( trx,  owner2_key  );
   PUSH_TX(db, trx);

   BOOST_TEST_MESSAGE( "Attempting to double spend the same commitments" );
   blind_tr.fee = core.amount(11);

   Out4B  = fc::ecc::blind_sum( {InB2,Out3B}, 1 ); // add InB2 - Out3b
   out4.commitment = fc::ecc::blind(Out4B,750-300-11);
   auto out4_amount = 750-300-10;
   out4.range_proof = fc::ecc::range_proof_sign( 0, out3.commitment, InB1, nonce1, 0, 0, 750-300-11 );
   blind_tr.outputs = {out4,out3};
   std::sort( blind_tr.outputs.begin(), blind_tr.outputs.end(),
              []( const blind_output& l, const blind_output& r )
              { return l.commitment < r.commitment; } );
   trx.operations = {blind_tr};
   BOOST_REQUIRE_THROW( PUSH_TX(db, trx, ~0), graphene::chain::blind_transfer_unknown_commitment );


   BOOST_TEST_MESSAGE( "Transfering from blind to nathan public" );
   out4.commitment = fc::ecc::blind(Out4B,750-300-10);

   transfer_from_blind_operation from_blind;
   from_blind.fee = core.amount(10);
   from_blind.to  = nathan.id;
   from_blind.amount = core.amount( out4_amount - 10 );
   from_blind.blinding_factor = Out4B;
   from_blind.inputs.push_back( {out4.commitment, out4.owner} );
   trx.operations = {from_blind};
   trx.clear_signatures();
   PUSH_TX(db, trx);

   BOOST_REQUIRE_EQUAL( get_balance( nathan, core ), 750-300-10-10 );

} FC_LOG_AND_RETHROW() }

// ---------------------------------------------------------------------------
// R14-05: unblind_to_pq_account_operation
//
// do_evaluate used to check only that each input commitment exists and is
// owned by the input owner. Nothing tied the claimed amount to the inputs, so
// an owner of any blinded balance could claim an arbitrary amount and
// do_apply would credit it (mint). The cases below require: a valid opening
// passes and conserves supply; a wrong amount, a wrong blinding factor, an
// out-of-range amount and a wrong asset are all rejected.
// ---------------------------------------------------------------------------

namespace {

authority make_blind_owner( const fc::ecc::private_key& key )
{
   return authority( 1, public_key_type( key.get_public_key() ), 1 );
}

// Adds a blinded balance whose Pedersen commitment is blind(blind, value).
// The negative cases use this so each one isolates a single unblind check.
fc::ecc::commitment_type add_blinded_balance( database& d, asset_id_type asset_id,
                                             const authority& owner,
                                             const fc::ecc::blind_factor_type& blind,
                                             uint64_t value )
{
   fc::ecc::commitment_type commitment = fc::ecc::blind( blind, value );
   d.create<blinded_balance_object>( [&]( blinded_balance_object& obj )
   {
      obj.asset_id   = asset_id;
      obj.owner      = owner;
      obj.commitment = commitment;
   } );
   return commitment;
}

// Moves chain time past the PQ hard fork while the default 365-day BSIP-141
// exit window is still open.
void advance_to_pq_exit_window( database_fixture& f )
{
   f.generate_blocks( HARDFORK_BTS_PQ_1_TIME + 10 );
   // PQ serialization is latch-governed (GOV-2), not time-based. Setting the
   // latch here mirrors how pq_hardfork_gate_tests.cpp activates PQ mode so
   // is_pq_serialization_active() returns true for the unblind exit-window tests.
   f.db.modify( f.db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
   });
   BOOST_REQUIRE( f.db.is_pq_serialization_active() );
}

// Fills in the fee, validates, signs and pushes an unblind operation.
// `signer` authorises the blinded-balance inputs (they appear in `other`).
// `fee_payer_signer` (optional) authorises the fee_payer account (added to
// required_active by operation_get_required_auth at operations.cpp:82).
processed_transaction push_unblind( database_fixture& f,
                                    const unblind_to_pq_account_operation& op,
                                    const fc::ecc::private_key& signer,
                                    const fc::ecc::private_key* fee_payer_signer = nullptr )
{
   f.trx.operations = { op };
   f.db.current_fee_schedule().set_fee( f.trx.operations.back() );
   f.trx.validate();
   test::set_expiration( f.db, f.trx );
   f.sign( f.trx, signer );
   if( fee_payer_signer )
      f.sign( f.trx, *fee_payer_signer );
   processed_transaction result = PUSH_TX( f.db, f.trx );
   f.trx.clear();
   return result;
}

} // namespace

BOOST_AUTO_TEST_CASE( unblind_requires_valid_pedersen_opening )
{ try {
   ACTORS( (dan)(nathan) )
   const asset_object& core = asset_id_type()(db);
   transfer( account_id_type()(db), dan, core.amount( 100000 ) );

   auto owner_key = generate_private_key( "unblind-owner" );
   const authority owner = make_blind_owner( owner_key );
   auto blind_a = fc::sha256::hash( "unblind-blind-a" );
   auto blind_b = fc::sha256::hash( "unblind-blind-b" );

   blind_output out_a, out_b;
   out_a.owner = owner;
   out_a.commitment = fc::ecc::blind( blind_a, 250 );
   out_a.range_proof = fc::ecc::range_proof_sign( 0, out_a.commitment, blind_a,
                                                 fc::sha256::hash( "nonce-a" ), 0, 0, 250 );
   out_b.owner = owner;
   out_b.commitment = fc::ecc::blind( blind_b, 750 );
   out_b.range_proof = fc::ecc::range_proof_sign( 0, out_b.commitment, blind_b,
                                                 fc::sha256::hash( "nonce-b" ), 0, 0, 750 );

   std::vector<blind_output> outputs{ out_a, out_b };
   std::sort( outputs.begin(), outputs.end(),
              []( const blind_output& l, const blind_output& r )
              { return l.commitment < r.commitment; } );

   transfer_to_blind_operation to_blind;
   to_blind.from = dan.id;
   to_blind.amount = core.amount( 1000 );
   to_blind.blinding_factor = fc::ecc::blind_sum( { blind_a, blind_b }, 2 );
   to_blind.outputs = outputs;
   trx.operations = { to_blind };
   db.current_fee_schedule().set_fee( trx.operations.back() );
   trx.validate();
   test::set_expiration( db, trx );
   sign( trx, dan_private_key );
   PUSH_TX( db, trx );
   trx.clear();

   advance_to_pq_exit_window( *this );
   BOOST_REQUIRE_EQUAL( core.dynamic_asset_data_id( db ).confidential_supply.value, 1000 );

   unblind_to_pq_account_operation op;
   op.amount = core.amount( 1000 );
   op.to = nathan.id;
   op.blinding_factor = fc::ecc::blind_sum( { blind_a, blind_b }, 2 );
   blind_input in_a, in_b;
   in_a.commitment = out_a.commitment; in_a.owner = owner;
   in_b.commitment = out_b.commitment; in_b.owner = owner;
   op.inputs.push_back( in_a );
   op.inputs.push_back( in_b );
   std::sort( op.inputs.begin(), op.inputs.end(),
              []( const blind_input& l, const blind_input& r )
              { return l.commitment < r.commitment; } );

   const int64_t nathan_before = get_balance( nathan, core );
   push_unblind( *this, op, owner_key, &nathan_private_key );

   // Supply conservation: the confidential pool loses exactly the unblinded
   // amount and the destination gains it minus the fee.
   BOOST_CHECK_EQUAL( core.dynamic_asset_data_id( db ).confidential_supply.value, 0 );
   BOOST_CHECK_EQUAL( get_balance( nathan, core ) - nathan_before,
                      op.amount.amount.value - op.fee.amount.value );

   const auto& cidx = db.get_index_type<blinded_balance_index>().indices().get<by_commitment>();
   BOOST_CHECK( cidx.find( out_a.commitment ) == cidx.end() );
   BOOST_CHECK( cidx.find( out_b.commitment ) == cidx.end() );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( unblind_rejects_wrong_amount )
{ try {
   ACTORS( (nathan) )
   const asset_object& core = asset_id_type()(db);
   auto owner_key = generate_private_key( "unblind-owner" );
   const authority owner = make_blind_owner( owner_key );
   auto blind = fc::sha256::hash( "unblind-wrong-amount" );
   auto commitment = add_blinded_balance( db, core.get_id(), owner, blind, 1000 );

   advance_to_pq_exit_window( *this );

   unblind_to_pq_account_operation op;
   op.amount = core.amount( 1001 ); // the input commitment opens to 1000
   op.to = nathan.id;
   op.blinding_factor = blind;
   blind_input in;
   in.commitment = commitment; in.owner = owner;
   op.inputs.push_back( in );

   BOOST_REQUIRE_THROW( push_unblind( *this, op, owner_key ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( unblind_rejects_wrong_blinding )
{ try {
   ACTORS( (nathan) )
   const asset_object& core = asset_id_type()(db);
   auto owner_key = generate_private_key( "unblind-owner" );
   const authority owner = make_blind_owner( owner_key );
   auto blind = fc::sha256::hash( "unblind-right-blind" );
   auto commitment = add_blinded_balance( db, core.get_id(), owner, blind, 1000 );

   advance_to_pq_exit_window( *this );

   unblind_to_pq_account_operation op;
   op.amount = core.amount( 1000 );
   op.to = nathan.id;
   op.blinding_factor = fc::sha256::hash( "unblind-wrong-blind" );
   blind_input in;
   in.commitment = commitment; in.owner = owner;
   op.inputs.push_back( in );

   BOOST_REQUIRE_THROW( push_unblind( *this, op, owner_key ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( unblind_rejects_out_of_range_amount )
{ try {
   ACTORS( (nathan) )
   const asset_object& core = asset_id_type()(db);
   auto owner_key = generate_private_key( "unblind-owner" );
   const authority owner = make_blind_owner( owner_key );
   auto blind = fc::sha256::hash( "unblind-out-of-range" );
   const uint64_t too_much = uint64_t( GRAPHENE_MAX_SHARE_SUPPLY ) + 1;
   auto commitment = add_blinded_balance( db, core.get_id(), owner, blind, too_much );

   advance_to_pq_exit_window( *this );

   unblind_to_pq_account_operation op;
   op.amount = core.amount( share_type( static_cast<int64_t>( too_much ) ) );
   op.to = nathan.id;
   op.blinding_factor = blind;
   blind_input in;
   in.commitment = commitment; in.owner = owner;
   op.inputs.push_back( in );

   // The commitment does open to the claimed value, so only the range bound
   // can reject this.
   BOOST_REQUIRE_THROW( push_unblind( *this, op, owner_key ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( unblind_rejects_wrong_asset )
{ try {
   ACTORS( (nathan) )
   const asset_object& core = asset_id_type()(db);
   const asset_object& other = create_user_issued_asset( "UNBLINDTEST" );
   auto owner_key = generate_private_key( "unblind-owner" );
   const authority owner = make_blind_owner( owner_key );
   auto blind = fc::sha256::hash( "unblind-wrong-asset" );
   // The blinded balance is in `other`; the operation claims core.
   auto commitment = add_blinded_balance( db, other.get_id(), owner, blind, 1000 );

   advance_to_pq_exit_window( *this );

   unblind_to_pq_account_operation op;
   op.amount = core.amount( 1000 );
   op.to = nathan.id;
   op.blinding_factor = blind;
   blind_input in;
   in.commitment = commitment; in.owner = owner;
   op.inputs.push_back( in );

   BOOST_REQUIRE_THROW( push_unblind( *this, op, owner_key ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
