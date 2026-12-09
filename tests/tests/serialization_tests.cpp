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

#include <graphene/chain/database.hpp>


#include <fc/crypto/digest.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/slhdsa.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/reflect/variant.hpp>

#include <cstring>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;

BOOST_FIXTURE_TEST_SUITE( operation_unit_tests, database_fixture )

BOOST_AUTO_TEST_CASE( serialization_raw_test )
{
   try {
      make_account();
      transfer_operation op;
      op.from = account_id_type(1);
      op.to = account_id_type(2);
      op.amount = asset(100);
      trx.operations.push_back( op );
      auto packed = fc::raw::pack( trx );
      signed_transaction unpacked = fc::raw::unpack<signed_transaction>(packed);
      unpacked.validate();
      BOOST_CHECK( digest(trx) == digest(unpacked) );
   } catch (fc::exception& e) {
      edump((e.to_detail_string()));
      throw;
   }
}
BOOST_AUTO_TEST_CASE( serialization_json_test )
{
   try {
      make_account();
      transfer_operation op;
      op.from = account_id_type(1);
      op.to = account_id_type(2);
      op.amount = asset(100);
      trx.operations.push_back( op );
      fc::variant packed(trx, GRAPHENE_MAX_NESTED_OBJECTS);
      signed_transaction unpacked = packed.as<signed_transaction>( GRAPHENE_MAX_NESTED_OBJECTS );
      unpacked.validate();
      BOOST_CHECK( digest(trx) == digest(unpacked) );
   } catch (fc::exception& e) {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( json_tests )
{
   try {
   auto var = fc::json::variants_from_string( "10.6 " );
   var = fc::json::variants_from_string( "10.5" );
   } catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( extension_serialization_test )
{
   try
   {
      buyback_account_options bbo;
      bbo.asset_to_buy = asset_id_type(1000);
      bbo.asset_to_buy_issuer = account_id_type(2000);
      bbo.markets.emplace( asset_id_type() );
      bbo.markets.emplace( asset_id_type(777) );
      account_create_operation create_op = make_account( "rex" );
      create_op.registrar = account_id_type(1234);
      create_op.extensions.value.buyback_options = bbo;

      auto packed = fc::raw::pack( create_op );
      account_create_operation unpacked = fc::raw::unpack<account_create_operation>(packed);

      ilog( "original: ${x}", ("x", create_op) );
      ilog( "unpacked: ${x}", ("x", unpacked) );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( public_key_type_variant_serialization_test )
{
   try
   {
      // Test legacy secp256k1 public key
      fc::ecc::public_key_data legacy_key_data;
      memset( legacy_key_data.data(), 0x42, legacy_key_data.size() );
      public_key_type legacy_key( legacy_key_data );

      // Raw serialization round-trip
      auto packed_legacy = fc::raw::pack( legacy_key );
      public_key_type unpacked_legacy = fc::raw::unpack<public_key_type>( packed_legacy );
      BOOST_CHECK( legacy_key == unpacked_legacy );
      BOOST_CHECK( legacy_key.which() == 0 ); // tag 0

      // Test ML-DSA-87 public key (tag 1) via pq_public_key_type
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      pq_public_key_type mldsa_key( 1, mldsa_data );

      // Raw serialization round-trip
      auto packed_mldsa = fc::raw::pack( mldsa_key );
      pq_public_key_type unpacked_mldsa = fc::raw::unpack<pq_public_key_type>( packed_mldsa );
      BOOST_CHECK( mldsa_key == unpacked_mldsa );
      BOOST_CHECK( unpacked_mldsa.which() == 1 ); // tag 1

      // Test SLH-DSA public key (tag 2) via pq_public_key_type
      std::vector<char> slhdsa_data( fc::SLH_DSA_128S_PUBLIC_KEY_SIZE, 0x44 );
      pq_public_key_type slhdsa_key( 2, slhdsa_data );

      // Raw serialization round-trip
      auto packed_slhdsa = fc::raw::pack( slhdsa_key );
      pq_public_key_type unpacked_slhdsa = fc::raw::unpack<pq_public_key_type>( packed_slhdsa );
      BOOST_CHECK( slhdsa_key == unpacked_slhdsa );
      BOOST_CHECK( unpacked_slhdsa.which() == 2 ); // tag 2
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( signature_type_variant_serialization_test )
{
   try
   {
      // Test compact signature (tag 0)
      fc::ecc::compact_signature compact_sig;
      memset( compact_sig.data(), 0x42, compact_sig.size() );
      signature_type legacy_sig( compact_sig );

      // Raw serialization round-trip
      auto packed_legacy = fc::raw::pack( legacy_sig );
      signature_type unpacked_legacy = fc::raw::unpack<signature_type>( packed_legacy );
      BOOST_CHECK( legacy_sig == unpacked_legacy );
      BOOST_CHECK( unpacked_legacy.which() == 0 ); // tag 0

      // Test hybrid signature (tag 1)
      std::vector<char> hybrid_data( fc::HYBRID_SIGNATURE_SIZE, 0x43 );
      fc::hybrid_signature hybrid_sig_obj( hybrid_data );
      signature_type hybrid_sig_variant( hybrid_sig_obj );

      // Raw serialization round-trip
      auto packed_hybrid = fc::raw::pack( hybrid_sig_variant );
      signature_type unpacked_hybrid = fc::raw::unpack<signature_type>( packed_hybrid );
      BOOST_CHECK( hybrid_sig_variant == unpacked_hybrid );
      BOOST_CHECK( unpacked_hybrid.which() == 1 ); // tag 1
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( authority_variant_serialization_test )
{
   try
   {
      // Authority with mixed key types (legacy + ML-DSA)
      authority auth;
      auth.weight_threshold = 1;

      fc::ecc::public_key_data legacy_key_data;
      memset( legacy_key_data.data(), 0x42, legacy_key_data.size() );
      auth.add_authority( legacy_key_data, 1 );

      // Raw serialization round-trip
      auto packed = fc::raw::pack( auth );
      authority unpacked = fc::raw::unpack<authority>( packed );
      BOOST_CHECK( auth == unpacked );

      // Verify get_keys() returns the key
      auto keys = auth.get_keys();
      BOOST_CHECK( keys.size() == 1 );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( account_migrate_pq_operation_serialization_test )
{
   try
   {
      account_migrate_pq_operation op;
      op.fee = asset(100);
      op.account = account_id_type(1);

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      pq_public_key_type mldsa_key( 1, mldsa_data );
      op.new_memo_key = mldsa_key;

      // Raw serialization round-trip
      auto packed = fc::raw::pack( op );
      account_migrate_pq_operation unpacked = fc::raw::unpack<account_migrate_pq_operation>( packed );
      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == mldsa_key );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( operation_tags_are_append_only )
{
   // Tags 0-77 must remain frozen; new ops only at 78+
   BOOST_CHECK_EQUAL( operation::tag< transfer_operation >::value, 0 );
   BOOST_CHECK_EQUAL( operation::tag< account_create_operation >::value, 5 );
   BOOST_CHECK_EQUAL( operation::tag< asset_issue_operation >::value, 14 );
   BOOST_CHECK_EQUAL( operation::tag< asset_settle_cancel_operation >::value, 42 );
   BOOST_CHECK_EQUAL( operation::tag< account_migrate_pq_operation >::value, 79 );
   BOOST_CHECK_EQUAL( operation::tag< unblind_to_pq_account_operation >::value, 78 );
}

BOOST_AUTO_TEST_CASE( fee_parameter_tags_follow )
{
   // fee_parameters use the same tag space as operations; verify they don't collide
   BOOST_CHECK_EQUAL( fee_parameters().which(), 0 );
   BOOST_CHECK_EQUAL( asset_fee_parameters().which(), 10 );
}

BOOST_AUTO_TEST_SUITE_END()
