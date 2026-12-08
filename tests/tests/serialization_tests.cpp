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
      // Test legacy secp256k1 public key (tag 0)
      fc::ecc::public_key_data legacy_key_data;
      memset( legacy_key_data.data(), 0x42, legacy_key_data.size() );
      public_key_type legacy_key( legacy_key_data );

      // Raw serialization round-trip
      auto packed_legacy = fc::raw::pack( legacy_key );
      public_key_type unpacked_legacy = fc::raw::unpack<public_key_type>( packed_legacy );
      BOOST_CHECK( legacy_key == unpacked_legacy );
      BOOST_CHECK( legacy_key.which() == 0 ); // tag 0

      // JSON serialization round-trip
      fc::variant json_legacy( legacy_key );
      public_key_type unpacked_legacy_json = json_legacy.as< public_key_type >();
      BOOST_CHECK( legacy_key == unpacked_legacy_json );

      // Test ML-DSA-87 public key (tag 1)
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      fc::mldsa87_public_key mldsa_key( mldsa_data );
      public_key_type mldsa_key_variant( mldsa_key );

      // Raw serialization round-trip
      auto packed_mldsa = fc::raw::pack( mldsa_key_variant );
      public_key_type unpacked_mldsa = fc::raw::unpack<public_key_type>( packed_mldsa );
      BOOST_CHECK( mldsa_key_variant == unpacked_mldsa );
      BOOST_CHECK( unpacked_mldsa.which() == 1 ); // tag 1

      // JSON serialization round-trip
      fc::variant json_mldsa( mldsa_key_variant );
      public_key_type unpacked_mldsa_json = json_mldsa.as< public_key_type >();
      BOOST_CHECK( mldsa_key_variant == unpacked_mldsa_json );

      // Test SLH-DSA public key (tag 3)
      std::vector<char> slhdsa_data( fc::SLH_DSA_128S_PUBLIC_KEY_SIZE, 0x44 );
      fc::slhdsa_public_key slhdsa_key( fc::slhdsa_variant::slhdsa_128s, slhdsa_data );
      public_key_type slhdsa_key_variant( slhdsa_key );

      // Raw serialization round-trip
      auto packed_slhdsa = fc::raw::pack( slhdsa_key_variant );
      public_key_type unpacked_slhdsa = fc::raw::unpack<public_key_type>( packed_slhdsa );
      BOOST_CHECK( slhdsa_key_variant == unpacked_slhdsa );
      BOOST_CHECK( unpacked_slhdsa.which() == 3 ); // tag 3

      // SHA-256 key commitment (tag 4)
      sha256_key_commitment commitment;
      memset( commitment.data.data(), 0x45, commitment.data.size() );
      public_key_type commitment_key( commitment );

      auto packed_commitment = fc::raw::pack( commitment_key );
      public_key_type unpacked_commitment = fc::raw::unpack<public_key_type>( packed_commitment );
      BOOST_CHECK( commitment_key == unpacked_commitment );
      BOOST_CHECK( unpacked_commitment.which() == 4 ); // tag 4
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

      // JSON serialization round-trip
      fc::variant json_hybrid( hybrid_sig_variant );
      signature_type unpacked_hybrid_json = json_hybrid.as< signature_type >();
      BOOST_CHECK( hybrid_sig_variant == unpacked_hybrid_json );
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

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      fc::mldsa87_public_key mldsa_key( mldsa_data );
      auth.add_authority( mldsa_key, 1 );

      // Raw serialization round-trip
      auto packed = fc::raw::pack( auth );
      authority unpacked = fc::raw::unpack<authority>( packed );
      BOOST_CHECK( auth == unpacked );

      // JSON serialization round-trip
      fc::variant json_auth( auth );
      authority unpacked_json = json_auth.as< authority >();
      BOOST_CHECK( auth == unpacked_json );

      // Verify get_keys() returns both key types
      auto keys = auth.get_keys();
      BOOST_CHECK( keys.size() == 2 );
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
      fc::mldsa87_public_key mldsa_key( mldsa_data );
      op.new_memo_key = mldsa_key;

      // Raw serialization round-trip
      auto packed = fc::raw::pack( op );
      account_migrate_pq_operation unpacked = fc::raw::unpack<account_migrate_pq_operation>( packed );
      BOOST_CHECK( op == unpacked );
      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( unpacked.new_memo_key.get() == mldsa_key );

      // JSON serialization round-trip
      fc::variant json_op( op );
      account_migrate_pq_operation unpacked_json = json_op.as< account_migrate_pq_operation >();
      BOOST_CHECK( op == unpacked_json );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_SUITE_END()
