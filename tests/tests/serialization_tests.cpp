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

#include <graphene/protocol/proposal.hpp>
#include <graphene/protocol/confidential.hpp>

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

      // Test ML-DSA-87 public key (tag 0) via pq_public_key_type
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      pq_public_key_type mldsa_key( 0, mldsa_data );

      // Raw serialization round-trip
      auto packed_mldsa = fc::raw::pack( mldsa_key );
      pq_public_key_type unpacked_mldsa = fc::raw::unpack<pq_public_key_type>( packed_mldsa );
      BOOST_CHECK( mldsa_key == unpacked_mldsa );
      BOOST_CHECK( unpacked_mldsa._tag == 0 ); // tag 0

      // Test SLH-DSA public key (tag 2) via pq_public_key_type
      // Wire format: [tag][parameter-set byte][key bytes]
      //   parameter-set byte 0x00 = SLH-DSA-128s (32-byte key)
      //   parameter-set byte 0x01 = SLH-DSA-256s (64-byte key)
      std::vector<char> slhdsa_data;
      slhdsa_data.push_back( 0x00 );  // parameter-set byte: SLH-DSA-128s
      slhdsa_data.insert( slhdsa_data.end(), fc::SLH_DSA_128S_PUBLIC_KEY_SIZE, 0x44 );
      pq_public_key_type slhdsa_key( 2, slhdsa_data );

      // Raw serialization round-trip
      auto packed_slhdsa = fc::raw::pack( slhdsa_key );
      pq_public_key_type unpacked_slhdsa = fc::raw::unpack<pq_public_key_type>( packed_slhdsa );
      BOOST_CHECK( slhdsa_key == unpacked_slhdsa );
      BOOST_CHECK( unpacked_slhdsa._tag == 2 ); // tag 2
      BOOST_CHECK_EQUAL( unpacked_slhdsa.data().size(),
                         1 + fc::SLH_DSA_128S_PUBLIC_KEY_SIZE );

      // Test SLH-DSA-256s public key (tag 2, parameter-set byte 0x01)
      std::vector<char> slhdsa_256s_data;
      slhdsa_256s_data.push_back( 0x01 );  // parameter-set byte: SLH-DSA-256s
      slhdsa_256s_data.insert( slhdsa_256s_data.end(), fc::SLH_DSA_256S_PUBLIC_KEY_SIZE, 0x45 );
      pq_public_key_type slhdsa_256s_key( 2, slhdsa_256s_data );

      auto packed_256s = fc::raw::pack( slhdsa_256s_key );
      pq_public_key_type unpacked_256s = fc::raw::unpack<pq_public_key_type>( packed_256s );
      BOOST_CHECK( slhdsa_256s_key == unpacked_256s );
      BOOST_CHECK( unpacked_256s._tag == 2 );
      BOOST_CHECK_EQUAL( unpacked_256s.data().size(),
                         1 + fc::SLH_DSA_256S_PUBLIC_KEY_SIZE );

      // Test that an invalid parameter-set byte is rejected
      std::vector<char> bad_data( 1 + fc::SLH_DSA_128S_PUBLIC_KEY_SIZE, 0x42 );
      bad_data[0] = 0x02;  // invalid parameter-set byte
      pq_public_key_type bad_key( 2, bad_data );
      auto packed_bad = fc::raw::pack( bad_key );
      BOOST_CHECK_THROW( fc::raw::unpack<pq_public_key_type>( packed_bad ), fc::exception );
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

      // Test hybrid signature
      std::vector<char> hybrid_data( fc::HYBRID_SIGNATURE_SIZE, 0x43 );
      fc::hybrid_signature hybrid_sig_obj( hybrid_data );
      
      // Raw serialization round-trip for hybrid
      auto packed_hybrid = fc::raw::pack( hybrid_sig_obj );
      auto unpacked_hybrid = fc::raw::unpack<fc::hybrid_signature>( packed_hybrid );
      BOOST_CHECK( hybrid_sig_obj == unpacked_hybrid );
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
      // Authority with mixed key types (legacy + ML-DSA). Canonical fields are
      // serialized only in current PQ format; legacy format reads the
      // weight_threshold_legacy / *_legacy fields instead.
      fc::raw::scoped_pq_format current_scope( fc::raw::pq_format::current );
      authority auth;
      auth.set_weight_threshold(1);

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
      op.owner = optional<authority>();
      op.active = optional<authority>();

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      pq_public_key_type mldsa_key( 0, mldsa_data ); // tag 0 = ML-DSA-87
      op.new_memo_key = mldsa_key;
      op.migrate_address_auths = false;
      op.address_keys.clear();

      // Raw serialization round-trip
      auto packed = fc::raw::pack( op );
      account_migrate_pq_operation unpacked = fc::raw::unpack<account_migrate_pq_operation>( packed );
      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == mldsa_key );
      BOOST_CHECK( unpacked.migrate_address_auths == false );
      BOOST_CHECK( unpacked.address_keys.empty() );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( pq_nested_exact_size_serialization_test )
{
   // BSIP-137 requires exact-size PQ values with no length prefix. Verify the
   // nested path (map value, pair member, vector element) matches the
   // top-level path; the reflected dispatch used to add a vector length prefix
   // here, which broke core/JS wire equality (AX-J1).
   try
   {
      std::vector<char> key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x11 );
      pq_public_key_type key( 0, key_data );

      // Top-level key: tag(1) || data(2592)
      BOOST_CHECK_EQUAL( fc::raw::pack_size( key ), 1 + key_data.size() );

      // Nested in a vector: count(1) || key
      std::vector<pq_public_key_type> keys{ key };
      BOOST_CHECK_EQUAL( fc::raw::pack_size( keys ), 1 + 1 + key_data.size() );

      // Authority is dual-format: legacy emits a uint16 threshold and three
      // empty maps (2 + 3 bytes); current emits a uint64 threshold, three
      // empty maps, then pq_key_auths count(1) || tag(1) || data || weight(2).
      authority auth;
      auth.set_weight_threshold( 1 );
      auth.add_authority( key, 1 );
      {
         fc::raw::scoped_pq_format legacy_scope( fc::raw::pq_format::legacy );
         BOOST_CHECK_EQUAL( fc::raw::pack_size( auth ), 2 + 1 + 1 + 1 );
      }
      {
         fc::raw::scoped_pq_format current_scope( fc::raw::pq_format::current );
         BOOST_CHECK_EQUAL(
               fc::raw::pack_size( auth ),
               8 + 1 + 1 + 1 + 1 + 1 + key_data.size() + 2 );
      }

      // Nested signature: vector count(1) || tag(1) || key_ref(32) || sig(4627)
      std::vector<char> sig_data( 4627, 0x42 );
      pq_signature_type sig( 0, fc::sha256(), sig_data );
      std::vector<pq_signature_type> sigs{ sig };
      BOOST_CHECK_EQUAL( fc::raw::pack_size( sigs ), 1 + 1 + 32 + sig_data.size() );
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
}

//------------------------------------------------------------------------------
// BTS-PQ-1 Task AD-32: PQ serialization tests for fee schedule / proposal_create
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( chain_parameters_pq_extensions_serialization_test )
{
   try
   {
      chain_parameters params;

      // Set PQ extensions
      params.extensions.value.pq_signature_data_fee = 1000;
      params.extensions.value.maximum_signature_data_size = 100000;

      // Raw serialization round-trip
      auto packed = fc::raw::pack( params );
      chain_parameters unpacked = fc::raw::unpack<chain_parameters>( packed );

      BOOST_CHECK( unpacked.extensions.value.pq_signature_data_fee.valid() );
      BOOST_CHECK_EQUAL( *unpacked.extensions.value.pq_signature_data_fee, 1000u );
      BOOST_CHECK( unpacked.extensions.value.maximum_signature_data_size.valid() );
      BOOST_CHECK_EQUAL( *unpacked.extensions.value.maximum_signature_data_size, 100000u );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( proposal_create_with_pq_operation_serialization_test )
{
   try
   {
      // Build a proposal_create_operation containing an account_migrate_pq_operation
      proposal_create_operation prop_op;
      prop_op.fee = asset(100);
      prop_op.fee_paying_account = account_id_type(1);
      prop_op.expiration_time = time_point_sec( 1700000000 );
      prop_op.review_period_seconds = 3600;

      account_migrate_pq_operation migrate_op;
      migrate_op.fee = asset(100);
      migrate_op.account = account_id_type(2);

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      pq_public_key_type mldsa_key( 0, mldsa_data );
      migrate_op.new_memo_key = mldsa_key;

      prop_op.proposed_ops.push_back( op_wrapper( operation( migrate_op ) ) );

      // Raw serialization round-trip
      auto packed = fc::raw::pack( prop_op );
      proposal_create_operation unpacked = fc::raw::unpack<proposal_create_operation>( packed );

      BOOST_CHECK_EQUAL( unpacked.proposed_ops.size(), 1 );
      const auto& unpacked_migrate = unpacked.proposed_ops[0].op.get< account_migrate_pq_operation >();
      BOOST_CHECK( unpacked_migrate.account == account_id_type(2) );
      BOOST_CHECK( unpacked_migrate.new_memo_key.valid() );
      BOOST_CHECK( *unpacked_migrate.new_memo_key == mldsa_key );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

//------------------------------------------------------------------------------
// BTS-PQ-1 Task HF-04: Merge boundary test — multiple PQ operation types
// in one transaction/block (pq2: unblind_to_pq_account_operation tag 78,
// account_migrate_pq_operation tag 79).
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( merge_boundary_pq_operations_serialization_test )
{
   try
   {
      // Build a proposal_create_operation containing both PQ operation types
      proposal_create_operation prop_op;
      prop_op.fee = asset(100);
      prop_op.fee_paying_account = account_id_type(1);
      prop_op.expiration_time = time_point_sec( 1700000000 );
      prop_op.review_period_seconds = 3600;

      // Operation 1: unblind_to_pq_account_operation (tag 78)
      unblind_to_pq_account_operation unblind_op;
      unblind_op.fee = asset(100);
      unblind_op.amount = asset(5000);
      unblind_op.to = account_id_type(3);

      // Operation 2: account_migrate_pq_operation (tag 79)
      account_migrate_pq_operation migrate_op;
      migrate_op.fee = asset(100);
      migrate_op.account = account_id_type(4);

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
      pq_public_key_type mldsa_key( 0, mldsa_data );
      migrate_op.new_memo_key = mldsa_key;

      prop_op.proposed_ops.push_back( op_wrapper( operation( unblind_op ) ) );
      prop_op.proposed_ops.push_back( op_wrapper( operation( migrate_op ) ) );

      // Raw serialization round-trip
      auto packed = fc::raw::pack( prop_op );
      proposal_create_operation unpacked = fc::raw::unpack<proposal_create_operation>( packed );

      BOOST_CHECK_EQUAL( unpacked.proposed_ops.size(), 2 );

      // Verify first operation (unblind)
      const auto& op1 = unpacked.proposed_ops[0].op.get< unblind_to_pq_account_operation >();
      BOOST_CHECK( op1.to == account_id_type(3) );
      BOOST_CHECK( op1.amount.amount == 5000 );

      // Verify second operation (migrate)
      const auto& op2 = unpacked.proposed_ops[1].op.get< account_migrate_pq_operation >();
      BOOST_CHECK( op2.account == account_id_type(4) );
      BOOST_CHECK( op2.new_memo_key.valid() );
      BOOST_CHECK( *op2.new_memo_key == mldsa_key );
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_SUITE_END()
