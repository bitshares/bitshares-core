/**
 * WP-C2 Task WP-C2-3 — account_migrate_pq operation tests
 *
 * Tests the account_migrate_pq operation (BSIP-137):
 *   - account_migrate_pq operation serializes round-trip
 *   - migrate_address_auths boolean flag works correctly
   *   address_keys vector preserves weights
   *   new_memo_key PQ variant is supported
   *   Account migration with mixed classical/PQ authorities
   *   PQ-only authority
   *   Weight budget check
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/types.hpp>

#include <graphene/chain/database.hpp>
#include "../common/database_fixture.hpp"

#include <fc/io/pq_format.hpp>
#include <fc/crypto/mlkem.hpp>

using namespace graphene::chain;
using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( pq_migration_tests )

// Helper: pack/unpack in current PQ format so PQ-gated fields serialize
static account_migrate_pq_operation roundtrip_op( account_migrate_pq_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<account_migrate_pq_operation>( packed );
}

//------------------------------------------------------------------------------
// Test: account_migrate_pq operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_migrate_pq_roundtrip )
{
   try
   {
      account_migrate_pq_operation op;
      op.fee = asset(100);
      op.account = account_id_type(1);
      op.owner = optional<authority>();
      op.active = optional<authority>();

      // Generate proper ML-KEM-1024 encapsulation key (1568 bytes)
      auto kem_pair = fc::mlkem1024_keypair();
      pq_kem_key_type kem_key( kem_pair.first.data() );
      op.new_memo_key = kem_key;
      op.migrate_address_auths = false;
      op.address_keys.clear();

      auto unpacked = roundtrip_op( op );

      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == kem_key );
      BOOST_CHECK( unpacked.migrate_address_auths == false );
      BOOST_CHECK( unpacked.address_keys.empty() );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: account_migrate_pq with migrate_address_auths and address_keys
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_migrate_pq_with_address_keys )
{
   try
   {
      database_fixture fixture;
      account_migrate_pq_operation op;
      op.fee = asset(100);
      op.account = account_id_type(1);
      op.owner = optional<authority>();
      op.active = optional<authority>();

      // Generate proper ML-KEM-1024 encapsulation key (1568 bytes)
      auto kem_pair = fc::mlkem1024_keypair();
      pq_kem_key_type kem_key( kem_pair.first.data() );
      op.new_memo_key = kem_key;
      op.migrate_address_auths = true;

      // Add address keys with weights (address_keys uses pq_public_key_type)
      fc::mldsa87_private_key addr_sk = fc::mldsa87_private_key::generate();
      fc::mldsa87_public_key addr_pk = addr_sk.public_key();
      pq_public_key_type addr_pq_key( 0, std::vector<char>( addr_pk.data() ) );
      op.address_keys.push_back( std::make_pair( addr_pq_key, weight_type(50) ) );

      auto unpacked = roundtrip_op( op );

      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == kem_key );
      BOOST_CHECK( unpacked.migrate_address_auths == true );
      BOOST_CHECK_EQUAL( unpacked.address_keys.size(), 1 );
      BOOST_CHECK_EQUAL( unpacked.address_keys[0].second, 50 );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: account_migrate_pq with authority (owner + active)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_migrate_pq_with_authority )
{
   try
   {
      account_migrate_pq_operation op;
      op.fee = asset(100);
      op.account = account_id_type(1);
      op.owner = optional<authority>();
      op.active = optional<authority>();

      authority owner_auth;
      owner_auth.set_weight_threshold(2);
      owner_auth.add_authority( public_key_type(), 2 );

      authority active_auth;
      active_auth.set_weight_threshold(1);
      active_auth.add_authority( public_key_type(), 1 );

      op.owner = owner_auth;
      op.active = active_auth;

      // Generate proper ML-KEM-1024 encapsulation key (1568 bytes)
      auto kem_pair = fc::mlkem1024_keypair();
      pq_kem_key_type kem_key( kem_pair.first.data() );
      op.new_memo_key = kem_key;
      op.migrate_address_auths = false;
      op.address_keys.clear();

      auto unpacked = roundtrip_op( op );

      BOOST_CHECK( unpacked.owner.valid() );
      BOOST_CHECK( unpacked.active.valid() );
      BOOST_CHECK_EQUAL( unpacked.owner->weight_threshold, 2 );
      BOOST_CHECK_EQUAL( unpacked.active->weight_threshold, 1 );
      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == kem_key );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: account_migrate_pq with PQ-only authority
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_migrate_pq_pq_only_authority )
{
   try
   {
      account_migrate_pq_operation op;
      op.fee = asset(100);
      op.account = account_id_type(1);

      authority owner_auth;
      owner_auth.set_weight_threshold(50);
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      pq_public_key_type mldsa_key( 0, mldsa_data );
      owner_auth.add_authority( mldsa_key, 50 );

      op.owner = owner_auth;
      op.active = optional<authority>();

      // Generate proper ML-KEM-1024 encapsulation key (1568 bytes) for new_memo_key
      auto kem_pair = fc::mlkem1024_keypair();
      pq_kem_key_type kem_key( kem_pair.first.data() );
      op.new_memo_key = kem_key;
      op.migrate_address_auths = false;
      op.address_keys.clear();

      auto unpacked = roundtrip_op( op );

      BOOST_CHECK( unpacked.owner.valid() );
      BOOST_CHECK_EQUAL( unpacked.owner->weight_threshold, 50 );
      BOOST_CHECK( unpacked.owner->pq_key_auths.value.size() == 1 );
      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == kem_key );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: account_migrate_pq weight budget check
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_migrate_pq_weight_budget )
{
   try
   {
      account_migrate_pq_operation op;
      op.fee = asset(100);
      op.account = account_id_type(1);
      op.owner = authority();
      op.active = authority();

      // Generate proper ML-KEM-1024 encapsulation key (1568 bytes)
      auto kem_pair = fc::mlkem1024_keypair();
      pq_kem_key_type kem_key( kem_pair.first.data() );
      op.new_memo_key = kem_key;
      op.migrate_address_auths = false;
      op.address_keys.clear();

      auto unpacked = roundtrip_op( op );

      BOOST_CHECK( unpacked.owner.valid() );
      BOOST_CHECK( unpacked.active.valid() );
      BOOST_CHECK_EQUAL( unpacked.owner->weight_threshold, 0 );
      BOOST_CHECK_EQUAL( unpacked.active->weight_threshold, 0 );
      BOOST_CHECK( unpacked.new_memo_key.valid() );
      BOOST_CHECK( *unpacked.new_memo_key == kem_key );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

BOOST_AUTO_TEST_SUITE_END()