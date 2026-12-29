/**
 * BTS-KA-1 WP-K2 — key_transfer / key_claim / key_account_create operation tests
 *
 * Tests the three BTS-KA-1 operations (BSIP-154):
 *   - key_transfer_operation (op 81): serialize round-trip, validate, fee
 *   - key_claim_operation (op 82): serialize round-trip, validate, zero fee
 *   - key_account_create_operation (op 83): serialize round-trip, validate, fee
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/types.hpp>

#include <fc/io/pq_format.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/mldsa.hpp>

using namespace graphene::chain;
using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( ka_operation_tests )

// Helper: pack/unpack in current PQ format so PQ-gated fields serialize
static key_transfer_operation roundtrip_kt( key_transfer_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<key_transfer_operation>( packed );
}

static key_claim_operation roundtrip_kc( key_claim_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<key_claim_operation>( packed );
}

static key_account_create_operation roundtrip_kac( key_account_create_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<key_account_create_operation>( packed );
}

//------------------------------------------------------------------------------
// Test: key_transfer operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_transfer_roundtrip )
{
   try
   {
      key_transfer_operation op;
      op.fee = asset(100);
      op.from = account_id_type(1);
      op.amount = asset(5000);

      // 20-byte PQ key hash (all 0x42)
      std::array<unsigned char, 20> hash_data{};
      hash_data.fill( 0x42 );
      op.to_key_hash = pq_key_hash_type{ hash_data };

      auto unpacked = roundtrip_kt( op );

      BOOST_CHECK_EQUAL( unpacked.fee.amount, share_type(100) );
      BOOST_CHECK_EQUAL( unpacked.from, account_id_type(1) );
      BOOST_CHECK( !unpacked.to_key_hash.is_null() );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         unpacked.to_key_hash.data.begin(), unpacked.to_key_hash.data.end(),
         hash_data.begin(), hash_data.end() );
      BOOST_CHECK_EQUAL( unpacked.amount.amount, share_type(5000) );
      BOOST_CHECK( !op.memo.valid() ); // classical memo fields should be null
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_transfer validate() rejects null key hash
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_transfer_validate_rejects_null_hash )
{
   try
   {
      key_transfer_operation op;
      op.fee = asset(100);
      op.from = account_id_type(1);
      op.amount = asset(5000);
      // to_key_hash is default-constructed (all zeros = null)

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_transfer validate() rejects zero amount
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_transfer_validate_rejects_zero_amount )
{
   try
   {
      key_transfer_operation op;
      op.fee = asset(100);
      op.from = account_id_type(1);
      op.amount = asset(0);

      std::array<unsigned char, 20> hash_data{};
      hash_data.fill( 0x42 );
      op.to_key_hash = pq_key_hash_type{ hash_data };

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_roundtrip )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);

      // Raw ML-DSA-87 public key (2592 bytes of 0x42)
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.balance_owner_key = pq_public_key_type( 0, mldsa_data );

      key_balance_id_type bid( 1 );
      op.balances_to_claim.push_back( bid );

      auto unpacked = roundtrip_kc( op );

      BOOST_CHECK_EQUAL( unpacked.fee.amount, 0 );
      BOOST_CHECK_EQUAL( unpacked.deposit_to_account, account_id_type(5) );
      BOOST_CHECK_EQUAL( unpacked.balances_to_claim.size(), 1 );
      BOOST_CHECK_EQUAL( unpacked.balances_to_claim[0], bid );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim validate() rejects empty balances_to_claim
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_validate_rejects_empty )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);
      // balances_to_claim is empty

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim validate() rejects duplicate balance ids
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_validate_rejects_duplicates )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);

      key_balance_id_type bid( 1 );
      op.balances_to_claim.push_back( bid );
      op.balances_to_claim.push_back( bid ); // duplicate

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_account_create operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_account_create_roundtrip )
{
   try
   {
      key_account_create_operation op;
      op.fee = asset(1000);
      op.name = "alice";

      // Raw ML-DSA-87 public key
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.key = pq_public_key_type( 0, mldsa_data );

      auto unpacked = roundtrip_kac( op );

      BOOST_CHECK_EQUAL( unpacked.fee.amount, share_type(1000) );
      BOOST_CHECK_EQUAL( unpacked.name, "alice" );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         unpacked.key.data().begin(), unpacked.key.data().end(),
         mldsa_data.begin(), mldsa_data.end() );
      BOOST_CHECK( !unpacked.fee_paying_account.valid() );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_account_create validate() rejects empty name
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_account_create_validate_rejects_empty_name )
{
   try
   {
      key_account_create_operation op;
      op.fee = asset(1000);
      op.name = "";

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.key = pq_public_key_type( 0, mldsa_data );

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim fee is zero
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_fee_is_zero )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.balance_owner_key = pq_public_key_type( 0, mldsa_data );

      key_balance_id_type bid( 1 );
      op.balances_to_claim.push_back( bid );

      share_type fee = op.calculate_fee( key_claim_operation::fee_params_t() );
      BOOST_CHECK_EQUAL( fee, share_type(0) );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

BOOST_AUTO_TEST_SUITE_END()
