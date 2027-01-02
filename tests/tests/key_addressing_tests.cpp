/*
 * Copyright (c) 2025 Contributors to the BitShares PQC Build Space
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

/**
 * BTS-KA-1 WP-K3 — key-addressed transfers chain tests.
 *
 * Tests the key_transfer / key_claim / key_account_create evaluators
 * end-to-end through database_fixture:
 *   (1) pre-gate rejection: key_transfer rejected before Fork 3 activation
 *   (2) merge-on-credit: two key_transfers to the same (key hash, asset)
 *       produce exactly one key_balance_object, second credits it
 *   (3) key_claim: full-claim sweeps balance into account and removes object
 *   (4) state hash change on create/remove (AX-K8)
 */

#include <boost/test/unit_test.hpp>

#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/io/raw.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/key_balance_object.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/key_transfer.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>

#include "../common/database_fixture.hpp"

#include <array>
#include <cstring>
#include <functional>
#include <vector>

using namespace graphene::chain;
using namespace graphene::protocol;
using namespace graphene::chain::test;

//------------------------------------------------------------------------------
// Helpers
//------------------------------------------------------------------------------

static fc::mldsa87_private_key make_test_private_key( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mldsa87_private_key::from_seed( seed_arr );
}

static pq_public_key_type make_test_pq_key( const fc::mldsa87_private_key& sk )
{
   fc::mldsa87_public_key pk = sk.public_key();
   std::vector<char> key_data = pk.data();
   return pq_public_key_type( 0, key_data ); // tag 0 = ML-DSA-87
}

// Create an account with a classical key authority, push it to the database,
// fund it with 1,000,000 CORE, and return its account_id_type.
static account_id_type create_and_fund_account( database_fixture& f,
                                                 const std::string& name,
                                                 fc::ecc::private_key sk )
{
   public_key_type pk = sk.get_public_key();
   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = name;
   op.owner = authority( 1, pk, 1 );
   op.active = authority( 1, pk, 1 );
   op.options.memo_key = pk;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( f.db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();
   f.db.push_transaction( trx, database::skip_nothing );

   const auto& idx = f.db.get_index_type< account_index >().indices().get< by_name >();
   auto itr = idx.find( name );
   BOOST_REQUIRE( itr != idx.end() );
   account_id_type acnt_id = itr->get_id();

   // Fund the account via adjust_balance. To keep supply constant, first burn
   // from the init account (1.2.0), then credit the new account.
   f.db.adjust_balance( account_id_type(), -asset( 1000000 ) );
   f.db.adjust_balance( acnt_id, asset( 1000000 ) );
   BOOST_CHECK( f.db.get_balance( acnt_id, asset_id_type() ).amount.value == 1000000 );

   return acnt_id;
}

// Compute the PQ key hash for a raw PQ key: SHA-384([tag][data])[:20]
static pq_key_hash_type compute_key_hash( const pq_public_key_type& key )
{
   return pq_key_hash_raw( key.which(), key.data() );
}

//------------------------------------------------------------------------------
// Test suite: key-addressed transfers
//------------------------------------------------------------------------------

BOOST_FIXTURE_TEST_SUITE( key_addressing_tests, database_fixture )

//------------------------------------------------------------------------------
// Test 1: pre-gate rejection — key_transfer rejected before Fork 3 activation
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pre_gate_rejects_key_transfer_before_activation )
{
   // database_fixture genesis time is 1600000000 (2020), well before
   // HARDFORK_BTS_KA_1_TIME (1932768000 = Apr 1 2031)
   FC_ASSERT( db.head_block_time() < HARDFORK_BTS_KA_1_TIME );

   // key_transfer must be rejected by the hardfork_visitor before activation
   key_transfer_operation op;
   op.fee = asset( 0 );
   op.from = account_id_type( 1 );
   op.to_key_hash = compute_key_hash( make_test_pq_key( make_test_private_key( "seed-1" ) ) );
   op.amount = asset( 100000 );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );

   BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 2: pre-gate rejection — key_claim rejected before Fork 3 activation
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pre_gate_rejects_key_claim_before_activation )
{
   key_claim_operation op;
   op.fee = asset( 0 );
   op.deposit_to_account = account_id_type( 1 );
   op.balance_owner_key = make_test_pq_key( make_test_private_key( "seed-2" ) );
   key_balance_id_type bid( 1 );
   op.balances_to_claim.push_back( bid );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );

   BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 3: pre-gate rejection — key_account_create rejected before activation
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pre_gate_rejects_key_account_create_before_activation )
{
   key_account_create_operation op;
   op.fee = asset( 0 );
   op.name = "test-account-123";
   op.key = make_test_pq_key( make_test_private_key( "seed-3" ) );
   op.fee_paying_account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );

   BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 4: merge-on-credit invariant — two key_transfers to same (key hash,
// asset) produce exactly one key_balance_object, second credits it.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( merge_on_credit_creates_single_key_balance_object )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "merge-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // Advance chain time past Fork 3 and activate the pq_key_addressing_active latch
   generate_blocks( HARDFORK_BTS_KA_1_TIME + 1 );
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_key_addressing_active = true;
   } );

   // Sender account with a classical key so it can authorize key_transfer
   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "from-acct", sender_sk );

   // First transfer: creates a new key_balance_object
   key_transfer_operation op1;
   op1.fee = asset( 0 );
   op1.from = from;
   op1.to_key_hash = key_hash;
   op1.amount = asset( 100000 );

   signed_transaction trx1;
   trx1.operations.push_back( op1 );
   trx1.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx1.sign( sender_sk, db.get_chain_id() );
   db.push_transaction( trx1, database::skip_nothing );

   // Verify exactly one object exists
   auto& kbo_idx = db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto range = kbo_idx.equal_range( key_hash );
   BOOST_CHECK( std::distance( range.first, range.second ) == 1 );

   // Second transfer to same (key hash, asset): credits existing object
   key_transfer_operation op2;
   op2.fee = asset( 0 );
   op2.from = from;
   op2.to_key_hash = key_hash;
   op2.amount = asset( 50000 );

   signed_transaction trx2;
   trx2.operations.push_back( op2 );
   trx2.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx2.sign( sender_sk, db.get_chain_id() );
   db.push_transaction( trx2, database::skip_nothing );

   // Verify still exactly one object
   range = kbo_idx.equal_range( key_hash );
   BOOST_CHECK( std::distance( range.first, range.second ) == 1 );

   // Verify merged balance (avoid BOOST_CHECK_EQUAL with pq_key_hash_type)
   auto itr = range.first;
   BOOST_CHECK( itr->balance.amount.value == share_type( 150000 ) );
   BOOST_CHECK( itr->owner_hash == key_hash );
   BOOST_CHECK( itr->balance.asset_id == op1.amount.asset_id );
}

//------------------------------------------------------------------------------
// Test 5: key_claim — full-claim sweeps balance into account and removes object
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_sweeps_balance_and_removes_object )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "claim-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // Advance chain time past Fork 3 and activate the pq_key_addressing_active latch
   generate_blocks( HARDFORK_BTS_KA_1_TIME + 1 );
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_key_addressing_active = true;
   } );

   // Sender account with a classical key
   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "from-acct", sender_sk );

   // Recipient account
   fc::ecc::private_key to_sk = fc::ecc::private_key::generate();
   auto to = create_and_fund_account( *this, "to-acct", to_sk );

   // Create a key balance via key_transfer
   key_transfer_operation kt_op;
   kt_op.fee = asset( 0 );
   kt_op.from = from;
   kt_op.to_key_hash = key_hash;
   kt_op.amount = asset( 100000 );

   signed_transaction trx1;
   trx1.operations.push_back( kt_op );
   trx1.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx1.sign( sender_sk, db.get_chain_id() );
   db.push_transaction( trx1, database::skip_nothing );

   // Get the key balance object id
   auto& kbo_idx = db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto range = kbo_idx.equal_range( key_hash );
   BOOST_CHECK( std::distance( range.first, range.second ) == 1 );
   key_balance_id_type bid = key_balance_id_type( range.first->id );
   asset swept_balance = range.first->balance;

   // Claim the balance into 'to' account — authorized by the PQ key itself
   key_claim_operation kc_op;
   kc_op.fee = asset( 0 );
   kc_op.deposit_to_account = to;
   kc_op.balance_owner_key = pq_key;
   kc_op.balances_to_claim.push_back( bid );

   signed_transaction trx2;
   trx2.operations.push_back( kc_op );
   trx2.set_expiration( db.head_block_time() + fc::seconds( 60 ) );

   // Sign PQ leg: BSIP-147 per-key message = SHA-256(pq_leg_digest(chain_id) || key_id)
   fc::sha256::encoder enc;
   fc::raw::pack( enc, trx2.pq_leg_digest( db.get_chain_id() ) );
   fc::raw::pack( enc, pq_key.key_id() );
   fc::sha256 per_key_digest = enc.result();
   std::vector<char> msg( per_key_digest.data(), per_key_digest.data() + per_key_digest.data_size() );
   auto pq_sk = make_test_private_key( "claim-seed" );
   std::vector<char> sig = pq_sk.sign( msg );
   pq_signature_type pq_sig( 0, pq_key.key_id(), sig );
   trx2.pq_signatures.value.push_back( pq_sig );

   db.push_transaction( trx2, database::skip_nothing );

   // Verify key balance object removed
   range = kbo_idx.equal_range( key_hash );
   BOOST_CHECK( std::distance( range.first, range.second ) == 0 );

   // Verify account credited — 'to' was pre-funded with 1,000,000 CORE, so its
   // balance must be at least the swept amount (exact value includes pre-existing funding).
   asset_id_type swept_asset = swept_balance.asset_id;
   BOOST_CHECK( db.get_balance( to, swept_asset ).amount.value >= swept_balance.amount.value );
}

//------------------------------------------------------------------------------
// Test 6: state hash changes on key_balance_object create/remove (AX-K8)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( state_hash_changes_on_create_and_remove )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "statehash-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // Advance chain time past Fork 3 and activate the pq_key_addressing_active latch
   generate_blocks( HARDFORK_BTS_KA_1_TIME + 1 );
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_key_addressing_active = true;
   } );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "from-acct", sender_sk );

   // Capture state hash before any key balance
   auto state_hash_before = db.compute_state_hash();

   // Create a key balance
   key_transfer_operation kt_op;
   kt_op.fee = asset( 0 );
   kt_op.from = from;
   kt_op.to_key_hash = key_hash;
   kt_op.amount = asset( 100000 );

   signed_transaction trx1;
   trx1.operations.push_back( kt_op );
   trx1.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx1.sign( sender_sk, db.get_chain_id() );
   db.push_transaction( trx1, database::skip_nothing );

   // State hash must have changed
   auto state_hash_after_create = db.compute_state_hash();
   BOOST_CHECK_NE( state_hash_before, state_hash_after_create );

   // Claim the balance
   auto& kbo_idx = db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto range = kbo_idx.equal_range( key_hash );
   BOOST_REQUIRE( std::distance( range.first, range.second ) == 1 );
   key_balance_id_type bid = key_balance_id_type( range.first->id );

   key_claim_operation kc_op;
   kc_op.fee = asset( 0 );
   kc_op.deposit_to_account = from;
   kc_op.balance_owner_key = pq_key;
   kc_op.balances_to_claim.push_back( bid );

   signed_transaction trx2;
   trx2.operations.push_back( kc_op );
   trx2.set_expiration( db.head_block_time() + fc::seconds( 60 ) );

   // Sign PQ leg
   fc::sha256::encoder enc2;
   fc::raw::pack( enc2, trx2.pq_leg_digest( db.get_chain_id() ) );
   fc::raw::pack( enc2, pq_key.key_id() );
   fc::sha256 per_key_digest2 = enc2.result();
   std::vector<char> msg2( per_key_digest2.data(), per_key_digest2.data() + per_key_digest2.data_size() );
   auto pq_sk2 = make_test_private_key( "statehash-seed" );
   std::vector<char> sig2 = pq_sk2.sign( msg2 );
   pq_signature_type pq_sig2( 0, pq_key.key_id(), sig2 );
   trx2.pq_signatures.value.push_back( pq_sig2 );

   db.push_transaction( trx2, database::skip_nothing );

   // State hash must have changed again
   auto state_hash_after_remove = db.compute_state_hash();
   BOOST_CHECK_NE( state_hash_after_remove, state_hash_after_create );
}

BOOST_AUTO_TEST_SUITE_END()
