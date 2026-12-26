#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/types.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_types.hpp>

#include <vector>
#include <string>

using graphene::protocol::pq_signature_store;
using graphene::protocol::pq_signature_type;
using graphene::protocol::pq_signature_size_mismatch;
using graphene::protocol::pq_duplicate_key_reference;
using graphene::protocol::pq_signature_invalid_tag;
using graphene::protocol::pq_signature_count_exceeded;
using graphene::protocol::pq_signature_budget_exceeded;

//------------------------------------------------------------------------------
// Task 2.2: PQ Signature Store with Cheap Rejection
//------------------------------------------------------------------------------

// over_length_rejected_before_verify: signature with wrong length for its tag
// must be rejected before any expensive verification.
BOOST_AUTO_TEST_CASE( over_length_rejected_before_verify )
{
   pq_signature_store store;

   fc::sha256 key_ref = fc::sha256::hash( "test-key" );

   // ML-DSA-87 signature (tag 0) should be exactly 4627 bytes.
   // Provide 4628 bytes (one too many).
   std::vector<char> bad_sig( 4628, 0x42 );
   pq_signature_type sig( 0, key_ref, bad_sig );

   BOOST_CHECK_THROW( store.add( sig ), pq_signature_size_mismatch );
}

// duplicate_key_ref_rejected: adding two signatures with the same key_ref
// must be rejected.
BOOST_AUTO_TEST_CASE( duplicate_key_ref_rejected )
{
   pq_signature_store store;

   fc::sha256 key_ref = fc::sha256::hash( "duplicate-key" );

   std::vector<char> sig1( 4627, 0x41 );
   std::vector<char> sig2( 4627, 0x42 );

   pq_signature_type s1( 0, key_ref, sig1 );
   pq_signature_type s2( 0, key_ref, sig2 );

   store.add( s1 );
   BOOST_CHECK_THROW( store.add( s2 ), pq_duplicate_key_reference );
}

// 10000_sigs_rejected_cheaply: exceeding the count cap must be rejected
// cheaply (before verification).
BOOST_AUTO_TEST_CASE( count_cap_rejected_cheaply )
{
   pq_signature_store store( 3, 1000000 );  // max 3 signatures

   fc::sha256 key_ref1 = fc::sha256::hash( "key-1" );
   fc::sha256 key_ref2 = fc::sha256::hash( "key-2" );
   fc::sha256 key_ref3 = fc::sha256::hash( "key-3" );
   fc::sha256 key_ref4 = fc::sha256::hash( "key-4" );

   std::vector<char> sig_data( 4627, 0x41 );

   store.add( pq_signature_type( 0, key_ref1, sig_data ) );
   store.add( pq_signature_type( 0, key_ref2, sig_data ) );
   store.add( pq_signature_type( 0, key_ref3, sig_data ) );

   // Fourth signature should exceed count cap.
   BOOST_CHECK_THROW(
      store.add( pq_signature_type( 0, key_ref4, sig_data ) ),
      pq_signature_count_exceeded );
}

// byte_budget_exceeded: exceeding the byte budget must be rejected.
BOOST_AUTO_TEST_CASE( byte_budget_exceeded )
{
   pq_signature_store store( 1000, 10000 );  // max 10000 bytes

   fc::sha256 key_ref1 = fc::sha256::hash( "budget-key-1" );
   fc::sha256 key_ref2 = fc::sha256::hash( "budget-key-2" );

   std::vector<char> sig_data( 4627, 0x41 );

   // First signature: 1 + 32 + 4627 = 4660 bytes
   store.add( pq_signature_type( 0, key_ref1, sig_data ) );
   // Total: 4660 bytes, still under 10000

   // Second signature would bring total to 9320 bytes, still under
   store.add( pq_signature_type( 0, key_ref2, sig_data ) );
   // Total: 9320 bytes

   // Third signature would bring total to 13980 bytes, over 10000
   fc::sha256 key_ref3 = fc::sha256::hash( "budget-key-3" );
   BOOST_CHECK_THROW(
      store.add( pq_signature_type( 0, key_ref3, sig_data ) ),
      pq_signature_budget_exceeded );
}

// invalid_tag_rejected: unknown tag must be rejected.
BOOST_AUTO_TEST_CASE( invalid_tag_rejected )
{
   pq_signature_store store;

   fc::sha256 key_ref = fc::sha256::hash( "bad-tag" );
   std::vector<char> sig_data( 100, 0x42 );

   BOOST_CHECK_THROW(
      store.add( pq_signature_type( 99, key_ref, sig_data ) ),
      pq_signature_invalid_tag );
}

// hybrid_leg_binds_classical_sig: the hybrid PQ-leg digest binds the
// classical signature and key_ref.
BOOST_AUTO_TEST_CASE( hybrid_leg_binds_classical_sig )
{
   fc::sha256 chain_id = fc::sha256::hash( "chain-id" );
   fc::sha256 tx_digest = fc::sha256::hash( "tx-digest" );
   fc::sha256 key_ref = fc::sha256::hash( "key-ref" );

   std::vector<char> classical_sig1( 65, 0xaa );
   std::vector<char> classical_sig2( 65, 0xbb );

   auto digest1 = pq_signature_store::hybrid_leg_digest(
      chain_id, tx_digest, classical_sig1, key_ref );
   auto digest2 = pq_signature_store::hybrid_leg_digest(
      chain_id, tx_digest, classical_sig2, key_ref );

   // Different classical signatures must produce different digests.
   BOOST_CHECK( digest1 != digest2 );

   // Same inputs must produce the same digest.
   auto digest3 = pq_signature_store::hybrid_leg_digest(
      chain_id, tx_digest, classical_sig1, key_ref );
   BOOST_CHECK( digest1 == digest3 );

   // Different key_refs must produce different digests.
   fc::sha256 key_ref2 = fc::sha256::hash( "key-ref-2" );
   auto digest4 = pq_signature_store::hybrid_leg_digest(
      chain_id, tx_digest, classical_sig1, key_ref2 );
   BOOST_CHECK( digest1 != digest4 );

   // Different chain_ids must produce different digests.
   fc::sha256 chain_id2 = fc::sha256::hash( "chain-id-2" );
   auto digest5 = pq_signature_store::hybrid_leg_digest(
      chain_id2, tx_digest, classical_sig1, key_ref );
   BOOST_CHECK( digest1 != digest5 );

   // Different tx_digests must produce different digests.
   fc::sha256 tx_digest2 = fc::sha256::hash( "tx-digest-2" );
   auto digest6 = pq_signature_store::hybrid_leg_digest(
      chain_id, tx_digest2, classical_sig1, key_ref );
   BOOST_CHECK( digest1 != digest6 );
}

// valid_signature_accepted: a correctly-formed ML-DSA-87 signature is accepted.
BOOST_AUTO_TEST_CASE( valid_signature_accepted )
{
   pq_signature_store store;

   fc::sha256 key_ref = fc::sha256::hash( "valid-key" );
   std::vector<char> sig_data( 4627, 0x42 );  // exact ML-DSA-87 size

   store.add( pq_signature_type( 0, key_ref, sig_data ) );

   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK( store.has_key_ref( key_ref ) );
   BOOST_CHECK_EQUAL( store.total_bytes(), 1u + 32u + 4627u );
}

// store_size_and_bytes_tracking: size() and total_bytes() track correctly.
BOOST_AUTO_TEST_CASE( store_size_and_bytes_tracking )
{
   pq_signature_store store;

   fc::sha256 key_ref1 = fc::sha256::hash( "track-1" );
   fc::sha256 key_ref2 = fc::sha256::hash( "track-2" );

   std::vector<char> sig_data( 4627, 0x42 );

   BOOST_CHECK_EQUAL( store.size(), 0u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 0u );

   store.add( pq_signature_type( 0, key_ref1, sig_data ) );
   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 4660u );  // 1 + 32 + 4627

   store.add( pq_signature_type( 0, key_ref2, sig_data ) );
   BOOST_CHECK_EQUAL( store.size(), 2u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 9320u );  // 2 * 4660
}

// expected_sig_size_matches_fc_codec: GOV-14 negative test for size-table drift.
// Verifies the pq_authorization size table stays in sync with the fc codec
// registry constants. If a codec constant changes but expected_sig_size() is
// not updated, this test fails.
BOOST_AUTO_TEST_CASE( expected_sig_size_matches_fc_codec )
{
   // ML-DSA-87 tag 0
   BOOST_CHECK_EQUAL(
      pq_signature_store::expected_sig_size( 0 ),
      fc::ML_DSA_87_SIGNATURE_SIZE );

   // ML-DSA-65 tag 1 reserved: zero size
   BOOST_CHECK_EQUAL(
      pq_signature_store::expected_sig_size( 1 ),
      uint32_t( 0 ) );

   // SLH-DSA tag 2 variable: zero size in table (variable-length)
   BOOST_CHECK_EQUAL(
      pq_signature_store::expected_sig_size( 2 ),
      uint32_t( 0 ) );

   // Hybrid tag 3
   BOOST_CHECK_EQUAL(
      pq_signature_store::expected_sig_size( 3 ),
      fc::HYBRID_SIGNATURE_SIZE );

   // Absent tag: zero size
   BOOST_CHECK_EQUAL(
      pq_signature_store::expected_sig_size(
         static_cast<uint8_t>( fc::raw::PQ_SIGNATURE_ABSENT_TAG ) ),
      uint32_t( 0 ) );

   // Invalid tag: zero size
   BOOST_CHECK_EQUAL(
      pq_signature_store::expected_sig_size( 99 ),
      uint32_t( 0 ) );
}

// wrong_size_rejected: GOV-14 negative test — a signature with a size that
// does not match expected_sig_size() must be rejected. This exercises the
// size-table drift path: if expected_sig_size() diverges from the actual
// codec size, valid signatures would be wrongly accepted or rejected.
BOOST_AUTO_TEST_CASE( wrong_size_rejected )
{
   pq_signature_store store;

   fc::sha256 key_ref = fc::sha256::hash( "wrong-size" );

   // One byte short of ML-DSA-87 size must be rejected.
   std::vector<char> short_sig( fc::ML_DSA_87_SIGNATURE_SIZE - 1, 0x42 );
   BOOST_CHECK_THROW(
      store.add( pq_signature_type( 0, key_ref, short_sig ) ),
      pq_signature_size_mismatch );

   // One byte over ML-DSA-87 size must be rejected.
   std::vector<char> long_sig( fc::ML_DSA_87_SIGNATURE_SIZE + 1, 0x42 );
   BOOST_CHECK_THROW(
      store.add( pq_signature_type( 0, key_ref, long_sig ) ),
      pq_signature_size_mismatch );

   // Correct size must be accepted.
   std::vector<char> exact_sig( fc::ML_DSA_87_SIGNATURE_SIZE, 0x42 );
   BOOST_CHECK_NO_THROW(
      store.add( pq_signature_type( 0, key_ref, exact_sig ) ) );
   BOOST_CHECK_EQUAL( store.size(), 1u );
}
