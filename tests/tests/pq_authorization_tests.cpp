#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_types.hpp>
#include <fc/crypto/pq_verifier.hpp>

#include <vector>
#include <string>
#include <array>
#include <cstring>
#include <functional>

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
BOOST_AUTO_TEST_SUITE( pq_authorization_tests )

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

// pq_signature_shuffle_order_independent: PQ signature verification outcome
// must be order-independent on the pq_signatures array. Two stores fed the
// same signatures in different orders must reach identical size, byte total,
// and key_ref membership; a duplicate key_ref must be rejected regardless of
// insertion order (dedup is order-independent) (EVID-7).
BOOST_AUTO_TEST_CASE( pq_signature_shuffle_order_independent )
{
   const std::size_t sig_size = fc::ML_DSA_87_SIGNATURE_SIZE;  // 4627

   // Distinct key_refs.
   fc::sha256 key_ref_a = fc::sha256::hash( "shuffle-key-a" );
   fc::sha256 key_ref_b = fc::sha256::hash( "shuffle-key-b" );
   fc::sha256 key_ref_c = fc::sha256::hash( "shuffle-key-c" );

   // Distinct ML-DSA-87-sized signature payloads.
   std::vector<char> sig_a( sig_size, 0xa1 );
   std::vector<char> sig_b( sig_size, 0xb2 );
   std::vector<char> sig_c( sig_size, 0xc3 );

   pq_signature_type s_a( 0, key_ref_a, sig_a );
   pq_signature_type s_b( 0, key_ref_b, sig_b );
   pq_signature_type s_c( 0, key_ref_c, sig_c );

   // Two identical sets, different insertion orders.
   pq_signature_store store_in_order;
   store_in_order.add( s_a );
   store_in_order.add( s_b );
   store_in_order.add( s_c );

   pq_signature_store store_shuffled;
   store_shuffled.add( s_c );
   store_shuffled.add( s_a );
   store_shuffled.add( s_b );

   // Same count and same byte total regardless of order.
   BOOST_CHECK_EQUAL( store_in_order.size(), store_shuffled.size() );
   BOOST_CHECK_EQUAL( store_in_order.size(), 3u );
   BOOST_CHECK_EQUAL( store_in_order.total_bytes(), store_shuffled.total_bytes() );
   BOOST_CHECK_EQUAL( store_in_order.total_bytes(),
                      3u * ( 1u + 32u + sig_size ) );

   // Same key_ref membership (std::set comparison is order-independent).
   BOOST_CHECK( store_in_order.key_refs() == store_shuffled.key_refs() );

   BOOST_CHECK( store_in_order.has_key_ref( key_ref_a ) );
   BOOST_CHECK( store_in_order.has_key_ref( key_ref_b ) );
   BOOST_CHECK( store_in_order.has_key_ref( key_ref_c ) );

   // Negative: reordering must not change acceptance outcome. A duplicate
   // key_ref is rejected in both orders (dedup is order-independent).
   BOOST_CHECK_THROW(
      store_in_order.add( pq_signature_type( 0, key_ref_a, sig_a ) ),
      pq_duplicate_key_reference );
   BOOST_CHECK_THROW(
      store_shuffled.add( pq_signature_type( 0, key_ref_a, sig_a ) ),
      pq_duplicate_key_reference );

   // Stores still identical after the rejected duplicate (no mutation).
   BOOST_CHECK_EQUAL( store_in_order.size(), store_shuffled.size() );
   BOOST_CHECK_EQUAL( store_in_order.total_bytes(), store_shuffled.total_bytes() );
   BOOST_CHECK( store_in_order.key_refs() == store_shuffled.key_refs() );
}

//------------------------------------------------------------------------------
// BLOCKER-12: Dual-verifier gating in transaction PQ leg paths
//
// Verifies that check_authority() invokes the dual verifier for tag 0
// ML-DSA-87 and tag 3 Hybrid PQ legs, fails closed when
// dual_verification_required() && !dual_verification_available(), and that the
// single-backend path still works when dual verification is not required.
//------------------------------------------------------------------------------

// Fixed chain id: pure protocol test with no database fixture.
static const graphene::protocol::chain_id_type blocker12_chain_id = fc::sha256::hash( std::string( "blocker-12-dual-verifier" ) );

// Helper: deterministic ML-DSA-87 keypair from a seed string.
inline fc::mldsa87_private_key blocker12_make_sk( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mldsa87_private_key::from_seed( seed_arr );
}

inline graphene::protocol::pq_public_key_type blocker12_make_pq_key( const fc::mldsa87_private_key& sk )
{
   fc::mldsa87_public_key pk = sk.public_key();
   return graphene::protocol::pq_public_key_type( 0, pk.data() );
}

// BSIP-147 per-key message, mirroring check_authority().
inline fc::sha256 blocker12_per_key_msg( const graphene::protocol::signed_transaction& trx,
                                         const graphene::protocol::pq_public_key_type& key )
{
   fc::sha256::encoder enc;
   fc::raw::pack( enc, trx.pq_leg_digest( blocker12_chain_id ) );
   fc::raw::pack( enc, key.key_id() );
   return enc.result();
}

inline std::vector<char> blocker12_sign_pq_leg( const fc::mldsa87_private_key& sk,
                                                const graphene::protocol::signed_transaction& trx,
                                                const graphene::protocol::pq_public_key_type& key )
{
   fc::sha256 digest = blocker12_per_key_msg( trx, key );
   std::vector<char> msg( digest.data(), digest.data() + digest.data_size() );
   return sk.sign( msg );
}

// Production verifier entry point: signed_transaction::verify_authority
// recomputes the PQ-leg digest from the transaction, exactly as a node does.
inline void blocker12_verify_trx_authority(
   const graphene::protocol::signed_transaction& trx,
   const graphene::protocol::authority& auth,
   const graphene::protocol::pq_signature_store* store )
{
   auto get_active =
      [&auth]( graphene::protocol::account_id_type ) -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };
   trx.verify_authority( blocker12_chain_id, get_active, get_owner, get_custom,
                         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, store );
}

BOOST_AUTO_TEST_CASE( test_pq_dual_verifier_gating )
{
   auto sk = blocker12_make_sk( "blocker-12-seed" );
   auto pq_key = blocker12_make_pq_key( sk );

   graphene::protocol::authority auth;
   auth.set_weight_threshold( 1 );
   auth.pq_key_auths.value[ pq_key ] = 1;

   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );

   graphene::protocol::signed_transaction trx;
   trx.operations.push_back( op );

   // Valid ML-DSA-87 signature (4627 bytes).
   std::vector<char> valid_sig = blocker12_sign_pq_leg( sk, trx, pq_key );
   BOOST_CHECK_EQUAL( valid_sig.size(), fc::ML_DSA_87_SIGNATURE_SIZE );

   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), valid_sig ) );

   // ---- Scenario 1: dual required but unavailable -> fail closed ----
   bool ( *saved_hook )() = fc::pq_dual_verification_available_test_hook;
   fc::pq_dual_verification_available_test_hook = []() { return false; };

   BOOST_CHECK( fc::dual_verification_required() );
   BOOST_CHECK( !fc::dual_verification_available() );

   // PQ-only authority: PQ not verified -> threshold not met -> rejected.
   BOOST_CHECK_THROW( blocker12_verify_trx_authority( trx, auth, &store ), fc::exception );

   // ---- Scenario 2: dual available -> dual path verifies ----
   fc::pq_dual_verification_available_test_hook = []() { return true; };
   BOOST_CHECK( fc::dual_verification_available() );
   BOOST_CHECK_NO_THROW( blocker12_verify_trx_authority( trx, auth, &store ) );

   // ---- Negative: tampered PQ signature rejected under dual build ----
   graphene::protocol::pq_signature_store bad_store;
   std::vector<char> tampered = valid_sig;
   tampered[0] ^= 0xff;
   bad_store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), tampered ) );
   BOOST_CHECK_THROW( blocker12_verify_trx_authority( trx, auth, &bad_store ), fc::exception );

   // Restore original hook.
   fc::pq_dual_verification_available_test_hook = saved_hook;

   // ---- Single-backend path works when dual is not required ----
   // pq_single_verify (primary backend only) accepts a validly signed message.
   fc::mldsa87_public_key pk = sk.public_key();
   fc::sha256 digest = blocker12_per_key_msg( trx, pq_key );
   std::vector<char> real_msg( digest.data(), digest.data() + digest.data_size() );
   BOOST_CHECK( fc::pq_single_verify( pk, real_msg, valid_sig ) );
   // Tampered signature rejected by single backend.
   BOOST_CHECK( !fc::pq_single_verify( pk, real_msg, tampered ) );
}

BOOST_AUTO_TEST_SUITE_END()
