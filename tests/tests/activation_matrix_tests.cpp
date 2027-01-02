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
 * LIABILITY, WHETHER IN AN CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

// RS-1 WP-R4 task 3: combined activation matrix test.
//
// Tests {serialization, key-addressing} latch states × representative PQ ops.
// Expected: pre-latch → reject with latch name; post-latch → apply.

#include <boost/test/unit_test.hpp>

#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/key_balance_object.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/key_sidechain.hpp>
#include <graphene/protocol/key_transfer.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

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
   return pq_public_key_type( 0, key_data );
}

static pq_key_hash_type compute_key_hash( const pq_public_key_type& key )
{
   return pq_key_hash_raw( key.which(), key.data() );
}

BOOST_FIXTURE_TEST_SUITE( activation_matrix_tests, database_fixture )

// Matrix cell 1: serialization OFF → all pq_ops rejected
BOOST_AUTO_TEST_CASE( serialization_off_rejects_all_pq_ops )
{
   auto pq_key = make_test_pq_key( make_test_private_key( "serial-off-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // op 81 key_transfer — rejected, serialization not active
   key_transfer_operation op1;
   op1.fee = asset( 0 );
   op1.from = account_id_type();
   op1.to_key_hash = key_hash;
   op1.amount = asset( 100000 );

   signed_transaction trx1;
   trx1.operations.push_back( op1 );
   trx1.set_expiration( this->db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( this->db.push_transaction( trx1, database::skip_nothing ), fc::exception );

   // op 91 key_to_key_transfer — rejected, serialization not active
   key_to_key_transfer_operation op2;
   op2.fee = asset( 0 );
   op2.from = key_hash;
   op2.from_key = pq_key;
   op2.to = key_hash;
   op2.amount = share_type( 100000 );
   op2.from_nonce = 0;

   signed_transaction trx2;
   trx2.operations.push_back( op2 );
   trx2.set_expiration( this->db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( this->db.push_transaction( trx2, database::skip_nothing ), fc::exception );
}

// Matrix cell 2: serialization ON, key-addressing OFF → key-addressing ops rejected
BOOST_AUTO_TEST_CASE( key_addressing_off_rejects_key_ops )
{
   this->generate_blocks( fc::time_point_sec( HARDFORK_BTS_PQ_1_TIME + 1 ) );
   this->db.modify( this->db.get_global_properties(),
      []( global_property_object& p ) {
         p.parameters.extensions.value.pq_serialization_active = true;
      } );
   BOOST_CHECK_EQUAL( this->db.is_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( this->db.get_global_properties().parameters.get_pq_key_addressing_active(), false );

   auto pq_key = make_test_pq_key( make_test_private_key( "ka-off-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // op 91 key_to_key_transfer — rejected, key-addressing latch not set
   key_to_key_transfer_operation op1;
   op1.fee = asset( 0 );
   op1.from = key_hash;
   op1.from_key = pq_key;
   op1.to = key_hash;
   op1.amount = share_type( 100000 );
   op1.from_nonce = 0;

   signed_transaction trx1;
   trx1.operations.push_back( op1 );
   trx1.set_expiration( this->db.head_block_time() + fc::seconds( 60 ) );
   BOOST_CHECK_THROW( this->db.push_transaction( trx1, database::skip_nothing ), fc::exception );
}

// Matrix cell 3: serialization ON, key-addressing ON → key-addressing ops accepted
BOOST_AUTO_TEST_CASE( both_latches_on_accepts_key_ops )
{
   this->generate_blocks( fc::time_point_sec( HARDFORK_BTS_KA_1_TIME + 1 ) );
   this->db.modify( this->db.get_global_properties(),
      []( global_property_object& p ) {
         p.parameters.extensions.value.pq_serialization_active = true;
         p.parameters.extensions.value.pq_key_addressing_active = true;
      } );
   BOOST_CHECK_EQUAL( this->db.is_pq_serialization_active(), true );
   BOOST_CHECK_EQUAL( this->db.get_global_properties().parameters.get_pq_key_addressing_active(), true );

   auto pq_key = make_test_pq_key( make_test_private_key( "ka-on-seed" ) );
   auto key_hash = compute_key_hash( pq_key );

   // Fund key balance via key_transfer (op 81, requires serialization only)
   fc::ecc::private_key from_sk = fc::ecc::private_key::generate();
   public_key_type from_pk = from_sk.get_public_key();
   account_create_operation acct_op;
   acct_op.registrar = GRAPHENE_TEMP_ACCOUNT;
   acct_op.name = "ka-from";
   acct_op.owner = authority( 1, from_pk, 1 );
   acct_op.active = authority( 1, from_pk, 1 );
   signed_transaction acct_trx;
   acct_trx.operations.push_back( acct_op );
   acct_trx.set_expiration( this->db.head_block_time() + fc::seconds( 60 ) );
   acct_trx.sign( from_sk, this->db.get_chain_id() );
   this->db.push_transaction( acct_trx, database::skip_nothing );

   const auto& aidx = this->db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "ka-from" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   account_id_type from = acnt_itr->get_id();

   this->db.adjust_balance( account_id_type(), -asset( 1000000 ) );
   this->db.adjust_balance( from, asset( 1000000 ) );

   key_transfer_operation kt_op;
   kt_op.fee = asset( 0 );
   kt_op.from = from;
   kt_op.to_key_hash = key_hash;
   kt_op.amount = asset( 1000000 );
   signed_transaction kt_trx;
   kt_trx.operations.push_back( kt_op );
   kt_trx.set_expiration( this->db.head_block_time() + fc::seconds( 60 ) );
   this->db.push_transaction( kt_trx, database::skip_nothing );

   // op 91 key_to_key_transfer — accepted, both latches set
   key_to_key_transfer_operation op1;
   op1.fee = asset( 1000 );
   op1.from = key_hash;
   op1.from_key = pq_key;
   op1.to = key_hash;
   op1.amount = share_type( 500000 );
   op1.from_nonce = 0;

   signed_transaction trx1;
   trx1.operations.push_back( op1 );
   trx1.set_expiration( this->db.head_block_time() + fc::seconds( 60 ) );
   trx1.validate();

   // ML-DSA-87 signature over canonical sidechain message
   size_t msg_size = fc::raw::pack_size( std::string( "BTS-PQ-K2K/v1" ) ) +
                     fc::raw::pack_size( op1.from ) +
                     fc::raw::pack_size( op1.to ) +
                     fc::raw::pack_size( op1.amount ) +
                     fc::raw::pack_size( op1.fee.asset_id ) +
                     fc::raw::pack_size( op1.fee.amount ) +
                     fc::raw::pack_size( op1.from_nonce );
   std::vector<char> msg_buf( msg_size );
   fc::datastream<char*> ds( msg_buf.data(), msg_buf.size() );
   fc::raw::pack( ds, std::string( "BTS-PQ-K2K/v1" ) );
   fc::raw::pack( ds, op1.from );
   fc::raw::pack( ds, op1.to );
   fc::raw::pack( ds, op1.amount );
   fc::raw::pack( ds, op1.fee.asset_id );
   fc::raw::pack( ds, op1.fee.amount );
   fc::raw::pack( ds, op1.from_nonce );

   auto sk = make_test_private_key( "ka-on-seed" );
   std::vector<char> sig = sk.sign( msg_buf );
   trx1.operations.back().get<key_to_key_transfer_operation>().signature = sig;

   this->db.push_transaction( trx1, database::skip_nothing );

   auto& kbo_idx = this->db.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto itr = kbo_idx.find( boost::make_tuple( key_hash, asset_id_type() ) );
   BOOST_REQUIRE( itr != kbo_idx.end() );
   BOOST_CHECK( itr->kdf_nonce == 1 );
}

// Matrix cell 4: key-addressing can be independently toggled at parameter level
BOOST_AUTO_TEST_CASE( key_addressing_toggle )
{
   this->generate_blocks( fc::time_point_sec( HARDFORK_BTS_PQ_1_TIME + 1 ) );
   this->db.modify( this->db.get_global_properties(),
      []( global_property_object& p ) {
         p.parameters.extensions.value.pq_serialization_active = true;
         p.parameters.extensions.value.pq_key_addressing_active = true;
      } );
   BOOST_CHECK_EQUAL( this->db.get_global_properties().parameters.get_pq_key_addressing_active(), true );

   this->db.modify( this->db.get_global_properties(),
      []( global_property_object& p ) {
         p.parameters.extensions.value.pq_key_addressing_active = false;
      } );
   BOOST_CHECK_EQUAL( this->db.get_global_properties().parameters.get_pq_key_addressing_active(), false );
}

BOOST_AUTO_TEST_SUITE_END()
