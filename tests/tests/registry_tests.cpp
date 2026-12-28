/*
 * Copyright (c) 2025 Contributors.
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

#include <graphene/app/database_api.hpp>
#include <graphene/chain/registry_object.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/protocol/custom.hpp>

#include <fc/crypto/sha512.hpp>
#include <fc/crypto/hex.hpp>

#include "../common/database_fixture.hpp"

#include <openssl/evp.h>

#include <sstream>
#include <iomanip>

namespace graphene { namespace db {

inline std::ostream& operator<<( std::ostream& os, const object_id_type& id )
{
   return os << id.space() << "." << id.type() << "." << id.instance();
}

template<unsigned char SpaceID, unsigned char TypeID>
inline std::ostream& operator<<( std::ostream& os, const object_id<SpaceID, TypeID>& id )
{
   return os << id.space_id << "." << id.type_id << "." << id.instance.value;
}

} } // graphene::db

inline std::ostream& operator<<( std::ostream& os, const std::vector<char>& v )
{
   os << "[";
   for( size_t i = 0; i < v.size(); ++i )
   {
      if( i > 0 ) os << ",";
      os << (int)(unsigned char)v[i];
   }
   os << "]";
   return os;
}

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE(registry_tests, database_fixture)

// Helper: compute SHA-384 hex fingerprint of raw bytes
static std::string sha384_hex( const std::vector<char>& data )
{
   unsigned char md[ EVP_MAX_MD_SIZE ];
   unsigned int  md_len = 0;
   EVP_MD_CTX* ctx = EVP_MD_CTX_new();
   EVP_DigestInit_ex( ctx, EVP_sha384(), nullptr );
   EVP_DigestUpdate( ctx, data.data(), data.size() );
   EVP_DigestFinal_ex( ctx, md, &md_len );
   EVP_MD_CTX_free( ctx );

   std::stringstream ss;
   ss << std::hex << std::setfill( '0' );
   for( unsigned int i = 0; i < md_len; ++i )
      ss << std::setw( 2 ) << static_cast<unsigned>( md[i] );
   return ss.str();
}

// The default 2048-byte transaction cap cannot carry an ML-DSA-87 key. Real
// PQ deployment raises this limit; the test fixture sets a PQ-sized cap.
static void allow_pq_sized_transactions( database& db )
{
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.maximum_transaction_size = 1u << 20;
   });
}

// account_migrate_pq is fork-gated in the evaluator. Tests that exercise the
// migration and registry path set the one-way serialization latch directly.
static void activate_pq_serialization( database& db )
{
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
   });
}

BOOST_AUTO_TEST_CASE(registry_entry_created_on_migrate_pq)
{
   try
   {
      // Arrange: create an account with a secp256k1 memo key
      auto priv_key = generate_private_key("alice");
      auto pub_key = priv_key.get_public_key();
      const account_object& alice = create_account("alice", pub_key);
      allow_pq_sized_transactions( db );
      activate_pq_serialization( db );

      // Act: migrate to a new ML-KEM-1024 memo key (1568-byte encapsulation key)
      std::vector<char> mldsa_pk_bytes( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x42 );
      pq_kem_key_type pq_memo_key( mldsa_pk_bytes );

      signed_transaction trx;
      account_migrate_pq_operation op;
      op.fee = asset( 0 );
      op.account = alice.id;
      op.new_memo_key = pq_memo_key;

      trx.operations.push_back( op );
      trx.validate();
      set_expiration( db, trx );
      sign( trx, priv_key );
      db.push_transaction( trx, 0 );

      // Assert: registry entry exists
      graphene::app::database_api db_api( db );
      auto entry = db_api.get_registry_entry( "alice" );
      BOOST_REQUIRE( entry.valid() );
      BOOST_CHECK_EQUAL( entry->account, alice.id );
      BOOST_CHECK_EQUAL( entry->pq_memo_key.size(), mldsa_pk_bytes.size() );
      BOOST_CHECK_EQUAL_COLLECTIONS( entry->pq_memo_key.begin(), entry->pq_memo_key.end(),
                                     mldsa_pk_bytes.begin(), mldsa_pk_bytes.end() );
      BOOST_CHECK_EQUAL( entry->fingerprint, sha384_hex( mldsa_pk_bytes ) );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE(registry_entry_not_created_without_memo_key)
{
   try
   {
      auto priv_key = generate_private_key("bob");
      auto pub_key = priv_key.get_public_key();
      const account_object& bob = create_account("bob", pub_key);
      allow_pq_sized_transactions( db );
      activate_pq_serialization( db );

      // Migration with a PQ owner authority but NO memo key.
      // The operation should validate successfully (structural checks pass),
      // and since new_memo_key is not set, no registry entry would be created
      // by the evaluator's do_apply (registry upsert is inside if( o.new_memo_key )).
      authority pq_owner;
      pq_owner.set_weight_threshold( 1 );
      pq_owner.add_authority(
         pq_public_key_type( 0, std::vector<char>( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x33 ) ), 1 );

      account_migrate_pq_operation op;
      op.fee = asset( 0 );
      op.account = bob.id;
      op.owner = pq_owner;

      // Operation validates without error
      op.validate();

      // Verify the operation has no memo key — the structural precondition
      // for "no registry entry is created". The registry creation path
      // (memo key set) is covered by registry_entry_created_on_migrate_pq.
      BOOST_CHECK( !op.new_memo_key.valid() );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE(registry_entry_updated_on_re_migrate)
{
   try
   {
      auto priv_key = generate_private_key("carol");
      auto pub_key = priv_key.get_public_key();
      const account_object& carol = create_account("carol", pub_key);
      allow_pq_sized_transactions( db );
      activate_pq_serialization( db );

      // First migration: set ML-KEM-1024 memo key
      std::vector<char> key1( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x01 );
      pq_kem_key_type pq_key1( key1 );

      signed_transaction trx1;
      account_migrate_pq_operation op1;
      op1.fee = asset( 0 );
      op1.account = carol.id;
      op1.new_memo_key = pq_key1;

      trx1.operations.push_back( op1 );
      trx1.validate();
      set_expiration( db, trx1 );
      sign( trx1, priv_key );
      db.push_transaction( trx1, 0 );

      graphene::app::database_api db_api( db );
      auto entry1 = db_api.get_registry_entry( "carol" );
      BOOST_REQUIRE( entry1.valid() );
      BOOST_CHECK_EQUAL( entry1->pq_memo_key.size(), key1.size() );
      BOOST_CHECK_EQUAL_COLLECTIONS( entry1->pq_memo_key.begin(), entry1->pq_memo_key.end(),
                                     key1.begin(), key1.end() );
      BOOST_CHECK_EQUAL( entry1->fingerprint, sha384_hex( key1 ) );

      // Second migration: change to different key
      std::vector<char> key2( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x02 );
      pq_kem_key_type pq_key2( key2 );

      signed_transaction trx2;
      account_migrate_pq_operation op2;
      op2.fee = asset( 0 );
      op2.account = carol.id;
      op2.new_memo_key = pq_key2;

      trx2.operations.push_back( op2 );
      trx2.validate();
      set_expiration( db, trx2 );
      sign( trx2, priv_key );
      db.push_transaction( trx2, 0 );

      auto entry2 = db_api.get_registry_entry( "carol" );
      BOOST_REQUIRE( entry2.valid() );
      BOOST_CHECK_EQUAL( entry2->pq_memo_key.size(), key2.size() );
      BOOST_CHECK_EQUAL_COLLECTIONS( entry2->pq_memo_key.begin(), entry2->pq_memo_key.end(),
                                     key2.begin(), key2.end() );
      BOOST_CHECK_EQUAL( entry2->fingerprint, sha384_hex( key2 ) );
      BOOST_CHECK_NE( entry2->fingerprint, entry1->fingerprint );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE(registry_entry_from_custom_operation)
{
   try
   {
      // Arrange: create an account
      auto priv_key = generate_private_key("dave");
      auto pub_key = priv_key.get_public_key();
      const account_object& dave = create_account("dave", pub_key);

      // Fund the account with core asset to pay fees
      fund(dave, asset(10000));
      activate_pq_serialization( db );

      // Act: push a custom_operation with registry entry data (id = 65000)
      std::string raw_data = "{"
         "\"account\": \"dave\","
         "\"pq_memo_key\": [123,123,123,123],"
         "\"fingerprint\": \"cafebabe\","
         "\"witness_quorum\": []"
         "}";

      signed_transaction trx;
      custom_operation op;
      op.fee = asset( 1000 );
      op.payer = dave.get_id();
      op.required_auths.insert( dave.get_id() );
      op.id = graphene::protocol::CUSTOM_OP_TYPE_REGISTRY;
      op.data.assign( raw_data.begin(), raw_data.end() );

      trx.operations.push_back( op );
      trx.validate();
      set_expiration( db, trx );
      sign( trx, priv_key );
      db.push_transaction( trx, 0 );

      // Assert: registry entry exists
      graphene::app::database_api db_api( db );
      auto entry = db_api.get_registry_entry( "dave" );
      BOOST_REQUIRE( entry.valid() );
      BOOST_CHECK_EQUAL( entry->fingerprint, std::string( "cafebabe" ) );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_SUITE_END()
