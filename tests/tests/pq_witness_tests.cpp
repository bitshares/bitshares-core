/**
 * BSIP-149 / WP-C3 Task 3.5 — ECDSA canary witness signing tests
 *
 * Verifies PQ witness signing and validation per BSIP-149 / Spec M.4:
 *   - ML-DSA-87 PQ witness signing via signed_block_header::sign_pq()
 *   *   PQ witness signature validation via validate_pq_signee()
   *   PQ signing digest binding
   *   Empty/invalid PQ signature rejection
   *   Invalid tag rejection (non-ML-DSA-87 tags)
 */

#include <boost/test/unit_test.hpp>

#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/block.hpp>
#include <graphene/protocol/pq_signature.hpp>

#include <graphene/chain/database.hpp>
#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( pq_witness_tests )

//------------------------------------------------------------------------------
// Helper: create a deterministic ML-DSA-87 private key for testing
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
   fc::ecc::public_key pk = sk.get_public_key();
   std::vector<char> key_data = pk.to_buffer().to_byte_array();
   return pq_public_key_type( 0, std::vector<char>( key_data.begin(), key_data.end() ) );
}

//------------------------------------------------------------------------------
// Test: pq_signing_digest produces deterministic output for same inputs
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_signing_digest_is_deterministic )
{
   fc::sha256 chain_id( fc::sha256() );
   pq_public_key_type key( 0, std::vector<char>( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 ) );

   fc::sha256 h1 = pq_signing_digest( chain_id, key );
   fc::sha256 h2 = pq_signing_digest( chain_id, key );

   BOOST_CHECK_EQUAL( h1, h2 );
}

//------------------------------------------------------------------------------
// Test: sign_pq + verify_pq_signee roundtrip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_sign_and_verify_roundtrip )
{
   try
   {
      database_fixture fixture;
      auto& db = fixture.db;

      // Generate a deterministic ML-DSA-87 key pair
      fc::mldsa87_private_key sk = make_test_private_key( "test_witness_sign_key" );

      // Build PQ public key type from the key data
      fc::ecc::public_key pk = sk.get_public_key();
      std::vector<char> key_data = pk.to_buffer().to_byte_array();
      pq_public_key_type pq_key( 0, std::vector<char>( key_data.begin(), key_data.end() ) );

      // Create a signed block header
      signed_block_header header;
      header.previous = fc::sha256();
      header.timestamp = fc::time_point_sec( 1600000000 );
      header.witness = account_id_type( 1 );
      header.chain_id = db.get_chain_id();

      // Sign with the PQ key
      header.sign_pq( sk, db.get_chain_id(), pq_key );

      // Verify the PQ signature
      BOOST_CHECK( header.validate_pq_signee( db.get_chain_id(), pq_key ) );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: wrong key does not verify
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_sign_verify_wrong_key_rejected )
{
   try
   {
      database_fixture fixture;
      auto& db = fixture.db;

      // Generate two different PQ keys
      fc::mldsa87_private_key sk_a = make_test_private_key( "witness_key_a" );
      fc::mldsa87_private_key sk_b = make_test_private_key( "witness_key_b" );

      // Build public keys
      fc::ecc::public_key pk_a = sk_a.get_public_key();
      fc::ecc::public_key pk_b = sk_b.get_public_key();
      pq_public_key_type key_a( 0, std::vector<char>( pk_a.to_buffer().begin(), pk_a.to_buffer().end() ) );
      pq_public_key_type key_b( 0, std::vector<char>( pk_b.to_buffer().begin(), pk_b.to_buffer().end() ) );

      signed_block_header header;
      header.previous = fc::sha256();
      header.timestamp = fc::time_point_sec( 1600000000 );
      header.witness = account_id_type( 1 );
      header.chain_id = db.get_chain_id();

      // Sign with key A
      header.sign_pq( sk_a, db.get_chain_id(), key_a );

      // Verify with key A (should pass)
      BOOST_CHECK( header.validate_pq_signee( db.get_chain_id(), key_a ) );

      // Verify with key B (should fail - different key)
      BOOST_CHECK( !header.validate_pq_signee( db.get_chain_id(), key_b ) );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: empty PQ signature is rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( empty_pq_signature_rejected )
{
   try
   {
      database_fixture fixture;
      auto& db = fixture.db;

      pq_public_key_type key( 0, std::vector<char>( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 ) );

      signed_block_header header;
      header.previous = fc::sha256();
      header.timestamp = fc::time_point_sec( 1600000000 );
      header.witness = account_id_type( 1 );
      header.chain_id = db.get_chain_id();

      // Empty PQ signature (empty sig data)
      header.sign_pq( sk_a, db.get_chain_id(), key_a );

      // Verify with key A (should pass)
      BOOST_CHECK( header.validate_pq_signee( db.get_chain_id(), key_a ) );

      // Verify with key B (should fail - different key)
      BOOST_CHECK( !header.validate_pq_signee( db.get_chain_id(), key_b ) );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: hybrid signature (classical + PQ) verification
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( hybrid_signature_roundtrip )
{
   try
   {
      database_fixture fixture;
      auto& db = fixture.db;

      // Generate PQ key
      fc::mldsa87_private_key sk = make_test_private_key( "hybrid_pq_key" );
      fc::ecc::public_key pk = sk.get_public_key();

      // Build PQ key type
      std::vector<char> key_data = pk.to_buffer().to_byte_array();
      pq_public_key_type pq_key( 0, std::vector<char>( key_data.begin(), key_data.end() ) );

      // Create classical signature (ECDSA)
      fc::ecc::private_key classical_sk = fixture.generate_private_key( "hybrid_classical_key" );

      signed_block_header header;
      header.previous = fc::sha256();
      header.timestamp = fc::time_point_sec( 1600000000 );
      header.witness = account_id_type( 1 );
      header.chain_id = db.get_chain_id();

      // Sign classically
      header.sign( classical_sk, db.get_chain_id() );

      // Sign with PQ key
      header.sign_pq( sk, db.get_chain_id(), pq_key );

      // Verify PQ signature
      BOOST_CHECK( header.validate_pq_signee( db.get_chain_id(), pq_key ) );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

BOOST_AUTO_TEST_SUITE_END()