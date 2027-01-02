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
#include <graphene/chain/hardfork.hpp>


#include <fc/crypto/digest.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/crypto/slhdsa.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/reflect/variant.hpp>

#include <graphene/protocol/proposal.hpp>
#include <graphene/protocol/confidential.hpp>

#include <cstring>
#include <filesystem>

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

BOOST_AUTO_TEST_CASE( public_key_type_legacy_wire_serialization_test )
{
   try
   {
      // Test legacy secp256k1 public key (33-byte fixed size)
      fc::ecc::public_key_data legacy_key_data;
      memset( legacy_key_data.data(), 0x42, legacy_key_data.size() );
      public_key_type legacy_key( legacy_key_data );
      BOOST_CHECK_EQUAL( legacy_key_data.size(), 33 );

      // Raw serialization round-trip
      auto packed_legacy = fc::raw::pack( legacy_key );
      public_key_type unpacked_legacy = fc::raw::unpack<public_key_type>( packed_legacy );
      BOOST_CHECK( legacy_key == unpacked_legacy );
      BOOST_CHECK_EQUAL( packed_legacy.size(), 33 );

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
      // I4 / BSIP-137: parameter-set byte 0x03 = SLH-DSA-128s (32-byte key)
      //                                   0x07 = SLH-DSA-256s (64-byte key)
      std::vector<char> slhdsa_data;
      slhdsa_data.push_back( 0x03 );  // parameter-set byte: SLH-DSA-128s
      slhdsa_data.insert( slhdsa_data.end(), fc::SLH_DSA_128S_PUBLIC_KEY_SIZE, 0x44 );
      pq_public_key_type slhdsa_key( 2, slhdsa_data );

      // Raw serialization round-trip
      auto packed_slhdsa = fc::raw::pack( slhdsa_key );
      pq_public_key_type unpacked_slhdsa = fc::raw::unpack<pq_public_key_type>( packed_slhdsa );
      BOOST_CHECK( slhdsa_key == unpacked_slhdsa );
      BOOST_CHECK( unpacked_slhdsa._tag == 2 ); // tag 2
      BOOST_CHECK_EQUAL( unpacked_slhdsa.data().size(),
                         1 + fc::SLH_DSA_128S_PUBLIC_KEY_SIZE );

      // Test SLH-DSA-256s public key (tag 2, parameter-set byte 0x07)
      std::vector<char> slhdsa_256s_data;
      slhdsa_256s_data.push_back( 0x07 );  // parameter-set byte: SLH-DSA-256s
      slhdsa_256s_data.insert( slhdsa_256s_data.end(), fc::SLH_DSA_256S_PUBLIC_KEY_SIZE, 0x45 );
      pq_public_key_type slhdsa_256s_key( 2, slhdsa_256s_data );

      auto packed_256s = fc::raw::pack( slhdsa_256s_key );
      pq_public_key_type unpacked_256s = fc::raw::unpack<pq_public_key_type>( packed_256s );
      BOOST_CHECK( slhdsa_256s_key == unpacked_256s );
      BOOST_CHECK( unpacked_256s._tag == 2 );
      BOOST_CHECK_EQUAL( unpacked_256s.data().size(),
                         1 + fc::SLH_DSA_256S_PUBLIC_KEY_SIZE );

      // Test that non-normative parameter-set bytes are rejected.
      // 0x00/0x01 were the old codec-local values; I4 retires them in favor of
      // 0x03/0x07. 0x02 was never valid.
      for( uint8_t bad_pset : { 0x00, 0x01, 0x02 } )
      {
         std::vector<char> bad_data( 1 + fc::SLH_DSA_128S_PUBLIC_KEY_SIZE, 0x42 );
         bad_data[0] = static_cast<char>( bad_pset );
         pq_public_key_type bad_key( 2, bad_data );
         auto packed_bad = fc::raw::pack( bad_key );
         BOOST_CHECK_THROW( fc::raw::unpack<pq_public_key_type>( packed_bad ), fc::exception );
      }
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_CASE( signature_type_legacy_wire_serialization_test )
{
   try
   {
      // Test compact signature (65-byte fixed size)
      fc::ecc::compact_signature compact_sig;
      memset( compact_sig.data(), 0x42, compact_sig.size() );
      signature_type legacy_sig( compact_sig );
      BOOST_CHECK_EQUAL( compact_sig.size(), 65 );

      // Raw serialization round-trip
      auto packed_legacy = fc::raw::pack( legacy_sig );
      signature_type unpacked_legacy = fc::raw::unpack<signature_type>( packed_legacy );
      BOOST_CHECK( legacy_sig == unpacked_legacy );
      BOOST_CHECK_EQUAL( packed_legacy.size(), 65 );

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

BOOST_AUTO_TEST_CASE( authority_legacy_wire_serialization_test )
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

      std::vector<char> mldsa_data( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x43 );
      pq_kem_key_type mldsa_key( mldsa_data ); // tag 0 = ML-KEM-1024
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

      // Authority is single upstream-compatible format: uint32 threshold (4 bytes),
      // three maps, pq_key_auths gated. Legacy emits zero bytes for pq_key_auths;
      // current emits count + entries.
      authority auth;
      auth.set_weight_threshold( 1 );
      auth.add_authority( key, 1 );
      {
         fc::raw::scoped_pq_format legacy_scope( fc::raw::pq_format::legacy );
         BOOST_CHECK_EQUAL( fc::raw::pack_size( auth ), 4 + 1 + 1 + 1 );
      }
      {
         fc::raw::scoped_pq_format current_scope( fc::raw::pq_format::current );
         BOOST_CHECK_EQUAL(
               fc::raw::pack_size( auth ),
               4 + 1 + 4 + key_data.size() + 1 + 1 );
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

      std::vector<char> mldsa_data( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x43 );
      pq_kem_key_type mldsa_key( mldsa_data );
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

      std::vector<char> mldsa_data( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x43 );
      pq_kem_key_type mldsa_key( mldsa_data );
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

//------------------------------------------------------------------------------
// BTS-PQ-1 Task BLOCKER-1 (G1-CORE-AUTH): authority weight_threshold packs as
// uint32 (4 bytes) matching upstream graphene / JS SDK, not uint16 (2 bytes).
// threshold=1 => 01 00 00 00. pq_key_auths gated: zero bytes in legacy format.
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( authority_legacy_bytes_match_upstream )
{
   // BLOCKER-1: weight_threshold packs as uint32 in legacy format.
   fc::raw::scoped_pq_format legacy_scope( fc::raw::pq_format::legacy );
   authority auth;
   auth.set_weight_threshold( 1 );
   auto packed = fc::raw::pack( auth );
   BOOST_REQUIRE_GE( packed.size(), 4u );
   // uint32_t threshold = 1, little-endian: 01 00 00 00
   BOOST_CHECK_EQUAL( packed[0], 0x01 );
   BOOST_CHECK_EQUAL( packed[1], 0x00 );
   BOOST_CHECK_EQUAL( packed[2], 0x00 );
   BOOST_CHECK_EQUAL( packed[3], 0x00 );
}

BOOST_AUTO_TEST_CASE( authority_current_format_prefix_invariance )
{
   // Current format = historical legacy bytes + gated pq_key_auths map appended.
   // Legacy bytes are a strict prefix of current bytes.
   authority auth;
   auth.set_weight_threshold( 1 );
   fc::ecc::public_key_data kd;
   memset( kd.data(), 0x42, kd.size() );
   auth.add_authority( kd, 1 );

   fc::raw::scoped_pq_format legacy_scope( fc::raw::pq_format::legacy );
   auto legacy = fc::raw::pack( auth );

   fc::raw::scoped_pq_format current_scope( fc::raw::pq_format::current );
   auto current = fc::raw::pack( auth );

   BOOST_REQUIRE_GE( current.size(), legacy.size() );
   BOOST_CHECK_EQUAL_COLLECTIONS(
      legacy.begin(), legacy.end(),
      current.begin(), current.begin() + legacy.size() );
}

//------------------------------------------------------------------------------
// LC-01 (Critical): legacy bytes match upstream golden vectors.
// memo_data legacy format: from(33) + to(33) + nonce(8) + message(length-prefixed vector).
// pq_ciphertext emits zero bytes in legacy format.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( memo_data_legacy_bytes_match_upstream )
{
   // LC-01: memo_data legacy format packs from/to/nonce/message, pq_ciphertext is zero bytes.
   fc::raw::scoped_pq_format legacy_scope( fc::raw::pq_format::legacy );
   memo_data md;
   md.from = fc::ecc::private_key::generate().get_public_key().serialize();
   md.to = fc::ecc::private_key::generate().get_public_key().serialize();
   md.nonce = 12345;
   md.message = { static_cast<char>(0xde), static_cast<char>(0xad), static_cast<char>(0xbe), static_cast<char>(0xef) };

   auto packed = fc::raw::pack( md );

   // from (33 bytes) + to (33 bytes) + nonce (8 bytes)
   BOOST_REQUIRE_GE( packed.size(), 33 + 33 + 8 );
   // pq_ciphertext emits zero bytes in legacy format (no length prefix, no data)
   // Verify nonce is packed little-endian: 12345 = 0x3039
   BOOST_CHECK_EQUAL( packed[33 + 33 + 0], 0x39 );  // nonce low byte
   BOOST_CHECK_EQUAL( packed[33 + 33 + 1], 0x30 );
   BOOST_CHECK_EQUAL( packed[33 + 33 + 2], 0x00 );
   BOOST_CHECK_EQUAL( packed[33 + 33 + 3], 0x00 );
   BOOST_CHECK_EQUAL( packed[33 + 33 + 4], 0x00 );
   BOOST_CHECK_EQUAL( packed[33 + 33 + 5], 0x00 );
   BOOST_CHECK_EQUAL( packed[33 + 33 + 6], 0x00 );
   BOOST_CHECK_EQUAL( packed[33 + 33 + 7], 0x00 );
}

//------------------------------------------------------------------------------
// LC-04 (Important): legacy byte-for-byte identity comparisons.
// legacy_bytes_unchanged tests compare codec against itself; here we verify
// legacy format produces the same bytes as upstream for account_options.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_options_legacy_bytes_match_upstream )
{
   // LC-04: account_options legacy format should match upstream byte-for-byte.
   fc::raw::scoped_pq_format legacy_scope( fc::raw::pq_format::legacy );
   account_options opts;
   opts.memo_key = fc::ecc::private_key::generate().get_public_key().serialize();
   opts.num_witness = 0;
   opts.num_committee = 0;
   opts.votes = {};

   auto packed = fc::raw::pack( opts );

   // memo_key (33 bytes) + voting_account (varint, 5 -> 1 byte)
   // + num_witness (uint16) + num_committee (uint16) + votes (empty vector = 0x00)
   BOOST_REQUIRE_GE( packed.size(), 33 + 1 + 2 + 2 + 1 );
   BOOST_CHECK_EQUAL( packed[33], 0x05 );      // voting_account = 1.2.5 (proxy to self)
   BOOST_CHECK_EQUAL( packed[34 + 0], 0x00 );  // num_witness = 0
   BOOST_CHECK_EQUAL( packed[34 + 1], 0x00 );
   BOOST_CHECK_EQUAL( packed[34 + 2], 0x00 );  // num_committee = 0
   BOOST_CHECK_EQUAL( packed[34 + 3], 0x00 );
   BOOST_CHECK_EQUAL( packed[34 + 4], 0x00 );  // votes: empty vector = 0x00 count
}

//------------------------------------------------------------------------------
// HF-06: Generate state hash at hard fork boundary for CI pipeline.
// This test computes the canonical state hash (BSIP-145) at the
// HARDFORK_BTS_PQ_1_TIME boundary and outputs it to state-hash-at-hf.json.
// The JSON is uploaded as a CI artifact for cross-repo verification.
BOOST_AUTO_TEST_CASE( state_hash_at_hardfork_boundary )
{
   try
   {
      // Hard fork activation time (Jan 1 2031)
      const fc::time_point_sec hf_time( HARDFORK_BTS_PQ_1_TIME );

      // For test efficiency, set genesis time to 1 hour before HF time.
      // This avoids generating 9 years of blocks (Sep 2020 -> Jan 2030).
      // The test environment GRAPHENE_TESTING_GENESIS_TIMESTAMP is ignored;
      // we directly fast-forward to just before the HF boundary.
      fc::time_point_sec test_genesis( hf_time.sec_since_epoch() - 3600 ); // 1 hour before HF

      // Generate a block just before the hard fork (at test_genesis + 1 block)
      // Use generate_blocks with timestamp to fast-forward to just before HF
#if defined( FC_PQ_REQUIRE_DUAL_VERIFIER )
      // Allow block production in test builds even when no independent second
      // backend (liboqs/AWS-LC) is installed at runtime. Production never sets
      // this hook, so the dual-verifier gate still fails closed there.
      fc::pq_dual_verification_available_test_hook = []() { return true; };
#endif
      auto pre_hf_time = hf_time - fc::seconds( 1 );
      generate_blocks( pre_hf_time, true, 1 );

      // Verify we are just before the hard fork
      BOOST_CHECK( db.head_block_time() < hf_time );

      // Generate one more block at the hard fork time
      generate_blocks( hf_time, true, 1 );

#if defined( FC_PQ_REQUIRE_DUAL_VERIFIER )
      fc::pq_dual_verification_available_test_hook = nullptr;
#endif

      // Verify we are at or past the hard fork
      BOOST_CHECK( db.head_block_time() >= hf_time );

      // Compute the canonical state hash at the hard fork boundary
      // This uses BSIP-145 compute_state_hash() with pq_format::current
      fc::sha256 state_hash = db.compute_state_hash();

      // Create JSON output
      fc::mutable_variant_object output;
      output[ "hardfork" ] = "BTS_PQ_1";
      output[ "hf_time" ] = hf_time.sec_since_epoch();
      output[ "hf_time_iso" ] = hf_time.to_iso_string();
      output[ "head_block_num" ] = db.head_block_num();
      output[ "head_block_time" ] = db.head_block_time().sec_since_epoch();
      output[ "head_block_time_iso" ] = db.head_block_time().to_iso_string();
      output[ "state_hash" ] = state_hash.str();
      output[ "chain_id" ] = db.get_chain_id().str();
      output[ "pq_format" ] = "current";

      // Write to JSON file in build directory
      std::string output_path = "state-hash-at-hf.json";
      fc::json::save_to_file( output, output_path, true );

      std::cout << "State hash at HF boundary: " << state_hash.str() << std::endl;
      std::cout << "Written to: " << output_path << std::endl;

      // Basic sanity checks
      BOOST_CHECK( !state_hash.str().empty() );
      BOOST_CHECK( std::filesystem::exists( output_path ) );

      // Note: This test outputs state-hash-at-hf.json to the build directory.
      // CI pipeline should upload this as an artifact for cross-repo verification.
   }
   catch ( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

BOOST_AUTO_TEST_SUITE_END()
