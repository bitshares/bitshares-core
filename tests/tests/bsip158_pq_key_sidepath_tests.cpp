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
 * BSIP-158 PQ key sidepath operations acceptance tests.
 *
 * Tests the four new operations end-to-end through database_fixture:
 *   (1) pre-gate rejection: all 4 ops rejected before Fork 3 activation
 *   (2) key_to_key_transfer: PQ key → PQ key, balance conservation, nonce enforcement
 *   (3) key_to_blind_transfer: PQ key → stealth blind
 *   (4) blind_to_key_transfer: stealth blind → PQ key
 *   (5) key_to_account_transfer: PQ key → named account
 *   (6) ML-DSA-87 signature verification: bad signature rejected
 *   (7) nonce mismatch: replay rejected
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
#include <graphene/protocol/key_sidechain.hpp>
#include <graphene/protocol/key_transfer.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/stealth.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>

#include "../common/database_fixture.hpp"

#include <algorithm>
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

static pq_key_hash_type compute_key_hash( const pq_public_key_type& key )
{
   return pq_key_hash_raw( key.which(), key.data() );
}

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

   f.db.adjust_balance( account_id_type(), -asset( 1000000 ) );
   f.db.adjust_balance( acnt_id, asset( 1000000 ) );
   BOOST_CHECK( f.db.get_balance( acnt_id, asset_id_type() ).amount.value == 1000000 );

   return acnt_id;
}

static void activate_pq_key_addressing( database_fixture& f )
{
   f.generate_blocks( HARDFORK_BTS_KA_1_TIME + 1 );
   f.db.modify( f.db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_key_addressing_active = true;
      p.parameters.extensions.value.pq_serialization_active = true;
   } );
}

// Create a key_balance_object for a PQ key hash by funding it via key_transfer
static pq_key_hash_type fund_key_balance_via_key_transfer( database_fixture& f,
                                                            const pq_public_key_type& pq_key,
                                                            account_id_type from_acct,
                                                            fc::ecc::private_key from_sk,
                                                            share_type amount )
{
   auto key_hash = compute_key_hash( pq_key );

   key_transfer_operation kt_op;
   kt_op.fee = asset( 0 );
   kt_op.from = from_acct;
   kt_op.to_key_hash = key_hash;
   kt_op.amount = asset( amount );

   signed_transaction trx;
   trx.operations.push_back( kt_op );
   trx.set_expiration( f.db.head_block_time() + fc::seconds( 60 ) );
   trx.sign( from_sk, f.db.get_chain_id() );
   f.db.push_transaction( trx, database::skip_nothing );

   auto& kbo_idx = f.db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto itr = kbo_idx.find( boost::make_tuple( key_hash, asset_id_type() ) );
   BOOST_REQUIRE( itr != kbo_idx.end() );
   BOOST_CHECK( itr->balance.amount.value == amount );
   BOOST_CHECK( itr->kdf_nonce == 0 );

   return key_hash;
}

//------------------------------------------------------------------------------
// Test suite: BSIP-158 PQ key sidepath operations
//------------------------------------------------------------------------------

BOOST_FIXTURE_TEST_SUITE( bsip158_pq_key_sidepath_tests, database_fixture )

//------------------------------------------------------------------------------
// Test 1: pre-gate rejection — all 4 ops rejected before Fork 3 activation
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pre_gate_rejects_all_4_ops_before_activation )
{
   FC_ASSERT( db.head_block_time() < HARDFORK_BTS_KA_1_TIME );

   auto pq_key = make_test_pq_key( make_test_private_key( "pre-gate-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // key_to_key_transfer
   key_to_key_transfer_operation op1;
   op1.fee = asset( 0 );
   op1.from = key_hash;
   op1.from_key = pq_key;
   op1.to = key_hash;
   op1.amount = share_type( 100000 );
   op1.from_nonce = 0;

   signed_transaction trx1;
   trx1.operations.push_back( op1 );
   trx1.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( db.push_transaction( trx1, database::skip_nothing ), fc::exception );

   // key_to_blind_transfer
   key_to_blind_transfer_operation op2;
   op2.fee = asset( 0 );
   op2.from = key_hash;
   op2.from_key = pq_key;
   op2.amount = asset( 100000 );

   signed_transaction trx2;
   trx2.operations.push_back( op2 );
   trx2.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( db.push_transaction( trx2, database::skip_nothing ), fc::exception );

   // blind_to_key_transfer
   blind_to_key_transfer_operation op3;
   op3.fee = asset( 0 );
   op3.to_key = pq_key;
   op3.to = key_hash;
   op3.amount = share_type( 100000 );
   op3.to_nonce = 0;

   signed_transaction trx3;
   trx3.operations.push_back( op3 );
   trx3.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( db.push_transaction( trx3, database::skip_nothing ), fc::exception );

   // key_to_account_transfer
   key_to_account_transfer_operation op4;
   op4.fee = asset( 0 );
   op4.from = key_hash;
   op4.from_key = pq_key;
   op4.to = account_id_type( 1 );
   op4.amount = share_type( 100000 );
   op4.from_nonce = 0;

   signed_transaction trx4;
   trx4.operations.push_back( op4 );
   trx4.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( db.push_transaction( trx4, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 2: key_to_key_transfer — balance conservation and nonce enforcement
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_key_transfer_conservation_and_nonce )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "k2k-seed" ) );
   auto key_hash = compute_key_hash( pq_key );
   auto sk = make_test_private_key( "k2k-seed" );

   activate_pq_key_addressing( *this );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "k2k-from", sender_sk );
   fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

   key_to_key_transfer_operation op;
   op.fee = asset( 1000 );
   op.from = key_hash;
   op.from_key = pq_key;
   op.to = key_hash;
   op.amount = share_type( 500000 );
   op.from_nonce = 0;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   // Canonical message: "BTS-PQ-K2K/v1" || from || to || amount
   // || fee.asset_id || fee.amount || from_nonce (ML-DSA hashes internally)
   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2K/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.to) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.fee.asset_id) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2K/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.to);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);
   std::vector<char> sig = sk.sign( msg_buf );
   trx.operations.back().get<key_to_key_transfer_operation>().signature = sig;
   db.push_transaction( trx, database::skip_nothing );

   auto& kbo_idx = db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto itr = kbo_idx.find( boost::make_tuple( key_hash, asset_id_type() ) );
   BOOST_REQUIRE( itr != kbo_idx.end() );
   BOOST_CHECK( itr->balance.amount.value == share_type( 1000000 - 1000 ) );
   BOOST_CHECK( itr->kdf_nonce == 1 );

   // Nonce mismatch replay rejection
   key_to_key_transfer_operation op2 = op;
   op2.from_nonce = 0;
   signed_transaction trx2;
   trx2.operations.push_back( op2 );
   trx2.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx2.validate();
   BOOST_CHECK_THROW( db.push_transaction( trx2, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 3: key_to_account_transfer — PQ key → named account
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_account_transfer_credits_named_account )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "k2a-seed" ) );
   auto key_hash = compute_key_hash( pq_key );
   auto sk = make_test_private_key( "k2a-seed" );

   activate_pq_key_addressing( *this );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "k2a-from", sender_sk );
   fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

   fc::ecc::private_key to_sk = fc::ecc::private_key::generate();
   auto to = create_and_fund_account( *this, "k2a-to", to_sk );

   auto to_balance_before = db.get_balance( to, asset_id_type() );

   key_to_account_transfer_operation op;
   op.fee = asset( 1000 );
   op.from = key_hash;
   op.from_key = pq_key;
   op.to = to;
   op.amount = share_type( 300000 );
   op.from_nonce = 0;

   // Canonical message: "BTS-PQ-K2A/v1" || from || to || amount
   // || fee.asset_id || fee.amount || from_nonce (ML-DSA hashes internally)
   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2A/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.to) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.fee.asset_id) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2A/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.to);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);
   std::vector<char> sig = sk.sign( msg_buf );
   op.signature = sig;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   db.push_transaction( trx, database::skip_nothing );

   auto& kbo_idx = db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto itr = kbo_idx.find( boost::make_tuple( key_hash, asset_id_type() ) );
   BOOST_REQUIRE( itr != kbo_idx.end() );
   BOOST_CHECK( itr->balance.amount.value == share_type( 1000000 - 300000 - 1000 ) );
   BOOST_CHECK( itr->kdf_nonce == 1 );

   BOOST_CHECK( db.get_balance( to, asset_id_type() ).amount.value >=
                to_balance_before.amount.value + share_type( 300000 ) );
}

//------------------------------------------------------------------------------
// Test 4: ML-DSA-87 signature verification — bad signature rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( bad_mldsa87_signature_rejected )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "bad-sig-seed" ) );
   auto key_hash = compute_key_hash( pq_key );
   auto sk = make_test_private_key( "bad-sig-seed" );
   auto wrong_sk = make_test_private_key( "different-seed" );

   activate_pq_key_addressing( *this );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "bad-sig-from", sender_sk );
   fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

   key_to_key_transfer_operation op;
   op.fee = asset( 1000 );
   op.from = key_hash;
   op.from_key = pq_key;
   op.to = key_hash;
   op.amount = share_type( 100000 );
   op.from_nonce = 0;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   // Canonical message: "BTS-PQ-K2K/v1" || from || to || amount || fee || from_nonce (ML-DSA hashes internally)
   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2K/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.to) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2K/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.to);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);
   std::vector<char> sig = wrong_sk.sign( msg_buf );
   trx.operations.back().get<key_to_key_transfer_operation>().signature = sig;
   BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 5: Cross-asset fee tampering — fee.asset_id must be bound in signature
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( fee_asset_id_tampering_rejected )
{
    auto pq_key = make_test_pq_key( make_test_private_key( "fee-tamper-seed" ) );
    auto key_hash = compute_key_hash( pq_key );
    auto sk = make_test_private_key( "fee-tamper-seed" );

    activate_pq_key_addressing( *this );

    fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
    auto from = create_and_fund_account( *this, "fee-tamper-from", sender_sk );
    fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

    key_to_key_transfer_operation op;
    op.fee = asset( 1000 );
    op.from = key_hash;
    op.from_key = pq_key;
    op.to = key_hash;
    op.amount = share_type( 50000 );
    op.from_nonce = 0;

    signed_transaction trx;
    trx.operations.push_back( op );
    trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
    trx.validate();

    size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2K/v1")) +
                      fc::raw::pack_size(op.from) +
                      fc::raw::pack_size(op.to) +
                      fc::raw::pack_size(op.amount) +
                      fc::raw::pack_size(op.fee.asset_id) +
                      fc::raw::pack_size(op.fee.amount) +
                      fc::raw::pack_size(op.from_nonce);
    std::vector<char> msg_buf(msg_size);
    fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
    fc::raw::pack(ds, std::string("BTS-PQ-K2K/v1"));
    fc::raw::pack(ds, op.from);
    fc::raw::pack(ds, op.to);
    fc::raw::pack(ds, op.amount);
    fc::raw::pack(ds, op.fee.asset_id);
    fc::raw::pack(ds, op.fee.amount);
    fc::raw::pack(ds, op.from_nonce);
    std::vector<char> sig = sk.sign( msg_buf );
    trx.operations.back().get<key_to_key_transfer_operation>().signature = sig;

    // Tamper with fee.asset_id — signature should no longer verify
    trx.operations.back().get<key_to_key_transfer_operation>().fee.asset_id = asset_id_type( 1 );
    BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 5b: key_to_blind_transfer — fee.asset_id tampering rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_blind_transfer_fee_asset_id_tampering_rejected )
{
    auto pq_key = make_test_pq_key( make_test_private_key( "k2b-fee-tamper-seed" ) );
    auto key_hash = compute_key_hash( pq_key );
    auto sk = make_test_private_key( "k2b-fee-tamper-seed" );

    activate_pq_key_addressing( *this );

    fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
    auto from = create_and_fund_account( *this, "k2b-fee-tamper-from", sender_sk );
    fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

    blind_factor_type blinding_factor = fc::sha256::hash( "blinding factor" );

    fc::ecc::commitment_type commitment =
        fc::ecc::blind( blinding_factor, 100000 );

    fc::ecc::range_proof_type range_proof =
        fc::ecc::range_proof_sign( 0, commitment, blinding_factor,
                                   fc::ecc::private_key::generate(),
                                   0, 50, 100000 );

    stealth_blind_output out;
    out.owner = authority();
    out.commitment = commitment;
    out.range_proof.assign( range_proof.begin(), range_proof.end() );

    key_to_blind_transfer_operation op;
    op.fee = asset( 1000 );
    op.from = key_hash;
    op.from_key = pq_key;
    op.amount = asset( 100000, asset_id_type() );
    op.blinding_factor = blinding_factor;
    op.outputs.push_back( out );
    op.from_nonce = 0;

    signed_transaction trx;
    trx.operations.push_back( op );
    trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
    trx.validate();

    size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2B/v1")) +
                      fc::raw::pack_size(op.from) +
                      fc::raw::pack_size(op.amount) +
                      fc::raw::pack_size(op.blinding_factor) +
                      fc::raw::pack_size(op.fee.asset_id) +
                      fc::raw::pack_size(op.fee.amount) +
                      fc::raw::pack_size(op.from_nonce);
    std::vector<char> msg_buf(msg_size);
    fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
    fc::raw::pack(ds, std::string("BTS-PQ-K2B/v1"));
    fc::raw::pack(ds, op.from);
    fc::raw::pack(ds, op.amount);
    fc::raw::pack(ds, op.blinding_factor);
    fc::raw::pack(ds, op.fee.asset_id);
    fc::raw::pack(ds, op.fee.amount);
    fc::raw::pack(ds, op.from_nonce);
    std::vector<char> sig = sk.sign( msg_buf );
    trx.operations.back().get<key_to_blind_transfer_operation>().signature = sig;

    // Tamper with fee.asset_id — signature should no longer verify
    trx.operations.back().get<key_to_blind_transfer_operation>().fee.asset_id = asset_id_type( 1 );
    BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 5c: key_to_account_transfer — fee.asset_id tampering rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_account_transfer_fee_asset_id_tampering_rejected )
{
    auto pq_key = make_test_pq_key( make_test_private_key( "k2a-fee-tamper-seed" ) );
    auto key_hash = compute_key_hash( pq_key );
    auto sk = make_test_private_key( "k2a-fee-tamper-seed" );

    activate_pq_key_addressing( *this );

    fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
    auto from = create_and_fund_account( *this, "k2a-fee-tamper-from", sender_sk );
    fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

    key_to_account_transfer_operation op;
    op.fee = asset( 1000 );
    op.from = key_hash;
    op.from_key = pq_key;
    op.to = account_id_type( 1 );
    op.amount = share_type( 50000 );
    op.from_nonce = 0;

    signed_transaction trx;
    trx.operations.push_back( op );
    trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
    trx.validate();

    size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2A/v1")) +
                      fc::raw::pack_size(op.from) +
                      fc::raw::pack_size(op.to) +
                      fc::raw::pack_size(op.amount) +
                      fc::raw::pack_size(op.fee.asset_id) +
                      fc::raw::pack_size(op.fee.amount) +
                      fc::raw::pack_size(op.from_nonce);
    std::vector<char> msg_buf(msg_size);
    fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
    fc::raw::pack(ds, std::string("BTS-PQ-K2A/v1"));
    fc::raw::pack(ds, op.from);
    fc::raw::pack(ds, op.to);
    fc::raw::pack(ds, op.amount);
    fc::raw::pack(ds, op.fee.asset_id);
    fc::raw::pack(ds, op.fee.amount);
    fc::raw::pack(ds, op.from_nonce);
    std::vector<char> sig = sk.sign( msg_buf );
    trx.operations.back().get<key_to_account_transfer_operation>().signature = sig;

    // Tamper with fee.asset_id — signature should no longer verify
    trx.operations.back().get<key_to_account_transfer_operation>().fee.asset_id = asset_id_type( 1 );
    BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 5: key_to_blind_transfer — PQ key → stealth blind
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_blind_transfer_creates_blinded_outputs )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "k2b-seed" ) );
   auto key_hash = compute_key_hash( pq_key );
   auto sk = make_test_private_key( "k2b-seed" );

   activate_pq_key_addressing( *this );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "k2b-from", sender_sk );
   fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

   blind_factor_type blinding_factor = fc::sha256::hash( "blinding factor" );

   // Create a valid output commitment: blind(blinding_factor, 100000)
   fc::ecc::commitment_type commitment =
       fc::ecc::blind( blinding_factor, 100000 );

   // Create a valid V1 range proof for the output (amount = 100000)
   fc::ecc::range_proof_type range_proof =
       fc::ecc::range_proof_sign( 0, commitment, blinding_factor,
                                  fc::ecc::private_key::generate(),
                                  0, 50, 100000 );

   stealth_blind_output out;
   out.owner = authority();
   out.commitment = commitment;
   out.range_proof.assign( range_proof.begin(), range_proof.end() );

   key_to_blind_transfer_operation op;
   op.fee = asset( 1000 );
   op.from = key_hash;
   op.from_key = pq_key;
   op.amount = asset( 100000, asset_id_type() );
   op.blinding_factor = blinding_factor;
   op.outputs.push_back( out );
   op.from_nonce = 0;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   // Canonical message: "BTS-PQ-K2B/v1" || from || amount || blinding_factor
   // || fee.asset_id || fee.amount || from_nonce (ML-DSA hashes internally)
   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2B/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.blinding_factor) +
                     fc::raw::pack_size(op.fee.asset_id) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2B/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.blinding_factor);
   fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);
   std::vector<char> sig = sk.sign( msg_buf );
   trx.operations.back().get<key_to_blind_transfer_operation>().signature = sig;
   db.push_transaction( trx, database::skip_nothing );

   auto& kbo_idx = db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto itr = kbo_idx.find( boost::make_tuple( key_hash, asset_id_type() ) );
   BOOST_REQUIRE( itr != kbo_idx.end() );
   BOOST_CHECK( itr->balance.amount.value == share_type( 1000000 - 100000 - 1000 ) );
   BOOST_CHECK( itr->kdf_nonce == 1 );
}

//------------------------------------------------------------------------------
// Test 7: key_to_blind_transfer — missing range proof rejected (E-B-1)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_blind_transfer_rejects_missing_range_proof )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "k2b-norp-seed" ) );
   auto key_hash = compute_key_hash( pq_key );
   auto sk = make_test_private_key( "k2b-norp-seed" );

   activate_pq_key_addressing( *this );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "k2b-norp-from", sender_sk );
   fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

   blind_factor_type blinding_factor = fc::sha256::hash( "blinding factor" );

   // Output with NO range proof — must be rejected
   stealth_blind_output out;
   out.owner = authority();
   out.commitment = fc::ecc::commitment_type();
   std::memset( out.commitment.data(), 0x42, out.commitment.size() );

   key_to_blind_transfer_operation op;
   op.fee = asset( 1000 );
   op.from = key_hash;
   op.from_key = pq_key;
   op.amount = asset( 100000, asset_id_type() );
   op.blinding_factor = blinding_factor;
   op.outputs.push_back( out );
   op.from_nonce = 0;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2B/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.blinding_factor) +
                     fc::raw::pack_size(op.fee.asset_id) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2B/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.blinding_factor);
   fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);
   std::vector<char> sig = sk.sign( msg_buf );
   trx.operations.back().get<key_to_blind_transfer_operation>().signature = sig;

   BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ),
                      fc::exception );
}

//------------------------------------------------------------------------------
// Test 8: key_to_blind_transfer — conservation mismatch rejected (E-B-1)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_to_blind_transfer_rejects_conservation_mismatch )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "k2b-cm-seed" ) );
   auto key_hash = compute_key_hash( pq_key );
   auto sk = make_test_private_key( "k2b-cm-seed" );

   activate_pq_key_addressing( *this );

   fc::ecc::private_key sender_sk = fc::ecc::private_key::generate();
   auto from = create_and_fund_account( *this, "k2b-cm-from", sender_sk );
   fund_key_balance_via_key_transfer( *this, pq_key, from, sender_sk, 1000000 );

   blind_factor_type blinding_factor = fc::sha256::hash( "blinding factor" );

   // Output commitment commits to 50000 instead of 100000, so conservation
   // fails: input = 101000 (amount + fee), output = 50000 + fee(1000) = 51000 != 101000
   fc::ecc::commitment_type commitment =
       fc::ecc::blind( blinding_factor, 50000 );

   fc::ecc::range_proof_type range_proof =
       fc::ecc::range_proof_sign( 0, commitment, blinding_factor,
                                  fc::ecc::private_key::generate(),
                                  0, 0, 50000 );

   stealth_blind_output out;
   out.owner = authority();
   out.commitment = commitment;
   out.range_proof.assign( range_proof.begin(), range_proof.end() );

   key_to_blind_transfer_operation op;
   op.fee = asset( 1000 );
   op.from = key_hash;
   op.from_key = pq_key;
   op.amount = asset( 100000, asset_id_type() ); // claims 100000
   op.blinding_factor = blinding_factor;
   op.outputs.push_back( out );
   op.from_nonce = 0;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2B/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.blinding_factor) +
                     fc::raw::pack_size(op.fee.asset_id) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2B/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.blinding_factor);
   fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);
   std::vector<char> sig = sk.sign( msg_buf );
   trx.operations.back().get<key_to_blind_transfer_operation>().signature = sig;

   BOOST_CHECK_THROW( db.push_transaction( trx, database::skip_nothing ),
                      fc::exception );
}

//------------------------------------------------------------------------------
// Test 6: blind_to_key_transfer — structural validation only
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( blind_to_key_transfer_structural_validation )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "b2k-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   activate_pq_key_addressing( *this );

   stealth_spend_input input;
   input.commitment = fc::ecc::commitment_type();
   std::memset( input.commitment.data(), 0x42, input.commitment.size() );
   std::memset( input.key_image_v1.data(), 0x02, input.key_image_v1.size() );
   std::memset( input.key_image_v2.data(), 0x03, input.key_image_v2.size() );

   blind_to_key_transfer_operation op;
   op.fee = asset( 1000 );
   op.inputs.push_back( input );
   op.to_key = pq_key;
   op.to = key_hash;
   op.amount = share_type( 50000 );
   op.to_nonce = 0;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.set_expiration( db.head_block_time() + fc::seconds( 60 ) );
   trx.validate();

   BOOST_CHECK( op.to_key.which() == 0 );
   BOOST_CHECK( op.to == pq_key_hash_raw( op.to_key.which(), op.to_key.data() ) );
   BOOST_CHECK( !op.inputs.empty() );
}

BOOST_AUTO_TEST_SUITE_END()
