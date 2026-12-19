#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/container/flat_fwd.hpp>

#include <array>
#include <vector>
#include <string>

using namespace graphene::chain;
using namespace graphene::protocol;
using namespace fc;

//------------------------------------------------------------------------------
// Task 2.3: Authority Checking over pq_key_auths
//------------------------------------------------------------------------------

// Helper: create a deterministic ML-DSA-87 key pair from a seed string
inline fc::mldsa87_private_key make_test_private_key( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mldsa87_private_key::from_seed( seed_arr );
}

inline pq_public_key_type make_test_pq_key( const fc::mldsa87_private_key& sk )
{
   fc::mldsa87_public_key pk = sk.public_key();
   std::vector<char> key_data = pk.data();
   return pq_public_key_type( 0, key_data ); // tag 0 = ML-DSA-87
}

// Sign a digest with the ML-DSA-87 private key, producing a signature over
// the BSIP-147 per-key message SHA-256(base_digest || key_id)
inline std::vector<char> sign_digest( const fc::mldsa87_private_key& sk, const fc::sha256& base_digest, const pq_public_key_type& key )
{
   fc::sha256::encoder enc;
   fc::raw::pack( enc, base_digest );
   fc::raw::pack( enc, key.key_id() );
   fc::sha256 per_key_digest = enc.result();
   std::vector<char> msg( per_key_digest.data(), per_key_digest.data() + per_key_digest.data_size() );
   return sk.sign( msg );
}

//------------------------------------------------------------------------------
// Test 1: PQ-only authority with valid ML-DSA-87 signature passes
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_only_account_transfers )
{
   // Create a real ML-DSA-87 key pair
   auto sk = make_test_private_key( "pq-only-transfer-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "pq-only-transfer-test" );
   std::vector<char> signature = sign_digest( sk, digest, pq_key );

   // Create signature store with the PQ signature using correct key_id()
   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), signature ) );

   // Create authority with PQ key auth
   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   auth.pq_key_auths.value[ pq_key ] = 1;

   // Verify authority should pass with real signature
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_NO_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ) );
}

//------------------------------------------------------------------------------
// Test 2: Hybrid signature with wrong PQ leg rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( hybrid_wrong_pq_leg_rejected )
{
   // Create a real ML-DSA-87 key pair for the PQ leg
   auto sk = make_test_private_key( "hybrid-pq-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "hybrid-wrong-pq-test" );
   std::vector<char> signature = sign_digest( sk, digest, pq_key );

   // Corrupt the signature
   signature[0] ^= 0xff;

   // Create hybrid signature: [65-byte classical][4627-byte ML-DSA-87]
   // Use empty classical signature (65 zero bytes) + corrupted PQ signature
   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::fill( hybrid_sig.begin(), hybrid_sig.begin() + 65, char(0) );
   std::copy( signature.begin(), signature.end(), hybrid_sig.begin() + 65 );

   // Create signature store with hybrid signature using correct key_id()
   graphene::protocol::pq_signature_store store;
   fc::sha256 key_ref = pq_key.key_id();
   store.add( graphene::protocol::pq_signature_type( 3, key_ref, hybrid_sig ) ); // tag 3 = Hybrid

   // Create authority with PQ key auth
   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   auth.pq_key_auths.value[ pq_key ] = 1;

   // Verify authority should fail with corrupted PQ leg
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 3: PQ key not in authority rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_key_not_in_authority_rejected )
{
   // Create a real ML-DSA-87 key pair
   auto sk = make_test_private_key( "pq-key-not-in-auth-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "pq-key-not-in-auth-test" );
   std::vector<char> signature = sign_digest( sk, digest, pq_key );

   // Create a DIFFERENT key for the authority
   auto sk2 = make_test_private_key( "different-key-seed" );
   auto pq_key2 = make_test_pq_key( sk2 );

   // Create signature store with signature from key1
   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), signature ) );

   // Create authority with key2 (not key1)
   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   auth.pq_key_auths.value[ pq_key2 ] = 1;

   // Verify authority should fail - key in store doesn't match authority
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 4: PQ signature doesn't satisfy classical key auth
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_sig_does_not_satisfy_classical_slot )
{
   // Create a real ML-DSA-87 key pair
   auto sk = make_test_private_key( "pq-sig-classical-slot-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "pq-sig-classical-slot-test" );
   std::vector<char> signature = sign_digest( sk, digest, pq_key );

   // Create signature store with PQ signature
   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), signature ) );

   // Create CLASSICAL-only authority (no PQ key auths)
   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   // Only classical key auth, no PQ key auth
   auth.key_auths[ public_key_type() ] = 1;

   // Verify authority should fail - PQ signature cannot satisfy classical-only authority
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 5: Mixed authority with classical alone accepted (pre-sunset)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( mixed_authority_classical_alone_accepted_flagged )
{
   // Create a real ML-DSA-87 key pair for the PQ part
   auto sk = make_test_private_key( "mixed-auth-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Create a classical key
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "mixed-auth-classical-alone-test" );
   std::vector<char> pq_signature = sign_digest( sk, digest, pq_key );

   // Create classical signature
   auto sig = class_sk.sign_compact( digest );
    std::vector<char> class_sig_data( sig.data(), sig.data() + 65 );

   // Create signature store with BOTH classical and PQ signatures
   graphene::protocol::pq_signature_store store;

   // Add PQ signature
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), pq_signature ) );

   // Create mixed authority: classical weight 1 + PQ weight 1, threshold 1
   // Classical alone should satisfy threshold (pre-sunset behavior)
   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   // Verify authority should pass with ONLY classical signature in the transaction
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;

   // Provide classical signature, empty PQ store (classical alone should suffice)
   fc::flat_set<graphene::protocol::public_key_type> class_sigs{ class_pk };
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   graphene::protocol::pq_signature_store empty_pq_store;

   BOOST_CHECK_NO_THROW(
      graphene::protocol::verify_authority(
         ops, class_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &empty_pq_store, digest ) );
}

//------------------------------------------------------------------------------
// Test 6: PQ authority rejects mismatched key type (AD-10-001)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_authority_rejects_mismatched_key_type )
{
   std::array<unsigned char, 32> seed{};
   for( size_t i = 0; i < seed.size(); ++i )
      seed[i] = static_cast<unsigned char>( i + 1 );
   fc::mldsa87_private_key sk = fc::mldsa87_private_key::from_seed( seed );
   fc::mldsa87_public_key pk = sk.public_key();
   const std::vector<char>& pk_data = pk.data();

   fc::sha256 digest = fc::sha256::hash( "pq-key-type-binding-test" );

   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   // Positive control: matching tag 0 key accepts the signature.
   graphene::protocol::pq_public_key_type ml_key( 0, pk_data );
   std::vector<char> signature = sign_digest( sk, digest, ml_key );
   graphene::protocol::pq_signature_store ok_store;
   ok_store.add( graphene::protocol::pq_signature_type( 0, ml_key.key_id(), signature ) );
   graphene::protocol::authority ok_auth;
   ok_auth.weight_threshold = 1;
   ok_auth.pq_key_auths.value[ ml_key ] = 1;
   auto get_ok_active = [&ok_auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &ok_auth; };
   auto get_ok_owner = get_ok_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;
   BOOST_CHECK_NO_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_ok_active, get_ok_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &ok_store, digest ) );

   // Mismatched key type: same ML-DSA-87 key bytes labelled tag 2 (SLH-DSA).
   graphene::protocol::pq_public_key_type wrong_type_key( 2, pk_data );
   graphene::protocol::pq_signature_store bad_store;
   bad_store.add( graphene::protocol::pq_signature_type( 0, wrong_type_key.key_id(), signature ) );
   graphene::protocol::authority bad_auth;
   bad_auth.weight_threshold = 1;
   bad_auth.pq_key_auths.value[ wrong_type_key ] = 1;
   auto get_bad_active = [&bad_auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &bad_auth; };
   auto get_bad_owner = get_bad_active;
   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_bad_active, get_bad_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &bad_store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 7: Reserved/agility PQ signature tags rejected (AD-10-005)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_authority_rejects_reserved_and_agility_tags )
{
   // Tag 1: ML-DSA-65 (reserved, never accept) — rejected at store boundary
   {
      std::array<unsigned char, 32> seed{};
      for( size_t i = 0; i < seed.size(); ++i )
         seed[i] = static_cast<unsigned char>( i + 1 );
      fc::mldsa87_private_key sk = fc::mldsa87_private_key::from_seed( seed );
      fc::mldsa87_public_key pk = sk.public_key();
      const std::vector<char>& pk_data = pk.data();

      fc::sha256 digest = fc::sha256::hash( "pq-reserved-tag-1-test" );
      std::vector<char> message( digest.data(), digest.data() + 32 );
      std::vector<char> signature = sk.sign( message );

      graphene::protocol::pq_public_key_type reserved_key( 1, pk_data );
      graphene::protocol::pq_signature_store store;
      BOOST_CHECK_THROW(
         store.add( graphene::protocol::pq_signature_type( 1, reserved_key.key_id(), signature ) ),
         fc::exception );
   }

   // Tag 2: SLH-DSA (agility slot, not used for account authority keys yet) —
   // accepted by store but earns no weight during verification, so authority
   // check fails due to insufficient weight.
   {
      fc::sha256 digest = fc::sha256::hash( "pq-agility-tag-2-test" );
      std::vector<char> message( digest.data(), digest.data() + 32 );

      // SLH-DSA signature: parameter-set byte || signature bytes (7856 total for 128s)
      std::vector<char> slhdsa_sig( 7856, 0x43 );
      slhdsa_sig[0] = 0x03; // SHA-256-128s parameter set

      graphene::protocol::pq_public_key_type agility_key( 2, std::vector<char>( 32, 0x55 ) );
      graphene::protocol::pq_signature_store store;
      store.add( graphene::protocol::pq_signature_type( 2, agility_key.key_id(), slhdsa_sig ) );

      graphene::protocol::authority auth;
      auth.weight_threshold = 1;
      auth.pq_key_auths.value[ agility_key ] = 1;

      auto get_active = [&auth]( graphene::protocol::account_id_type )
         -> const graphene::protocol::authority* { return &auth; };
      auto get_owner = get_active;
      graphene::protocol::custom_authority_lookup get_custom =
         []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
             graphene::protocol::rejected_predicate_map* )
         { return std::vector<graphene::protocol::authority>(); };
      fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
      fc::flat_set<graphene::protocol::account_id_type> empty_approvals;
      graphene::protocol::account_update_operation op;
      op.account = graphene::protocol::account_id_type( 1 );
      std::vector<graphene::protocol::operation> ops{ op };

      BOOST_CHECK_THROW(
         graphene::protocol::verify_authority(
            ops, empty_sigs, get_active, get_owner, get_custom,
            false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
            empty_approvals, empty_approvals, &store, digest ),
         fc::exception );
   }
}

//------------------------------------------------------------------------------
// Test 8: PQ 2-of-3 multisig with real ML-DSA-87 keys
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_multisig_2_of_3 )
{
   // Create 3 real ML-DSA-87 key pairs
   auto sk1 = make_test_private_key( "pq-multisig-seed-1" );
   auto sk2 = make_test_private_key( "pq-multisig-seed-2" );
   auto sk3 = make_test_private_key( "pq-multisig-seed-3" );
   auto pq_key1 = make_test_pq_key( sk1 );
   auto pq_key2 = make_test_pq_key( sk2 );
   auto pq_key3 = make_test_pq_key( sk3 );

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "pq-multisig-2-of-3-test" );
   std::vector<char> sig1 = sign_digest( sk1, digest, pq_key1 );
   std::vector<char> sig2 = sign_digest( sk2, digest, pq_key2 );

   // Create signature store with signatures from key1 and key2 (2 of 3)
   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key1.key_id(), sig1 ) );
   store.add( graphene::protocol::pq_signature_type( 0, pq_key2.key_id(), sig2 ) );

   // Create authority: 2-of-3 PQ multisig, threshold 2
   graphene::protocol::authority auth;
   auth.set_weight_threshold(2);
   auth.pq_key_auths.value[ pq_key1 ] = 1;
   auth.pq_key_auths.value[ pq_key2 ] = 1;
   auth.pq_key_auths.value[ pq_key3 ] = 1;

   // Verify authority should pass with 2 valid signatures
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_NO_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ) );
}

//------------------------------------------------------------------------------
// Test 9: And-hybrid authority requiring both legs
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( and_hybrid_requires_both_legs )
{
   // Create a real ML-DSA-87 key pair for the PQ leg
   auto sk = make_test_private_key( "and-hybrid-pq-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Create a classical key for the classical leg
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   // Create a test digest
   fc::sha256 digest = fc::sha256::hash( "and-hybrid-both-legs-test" );
   std::vector<char> pq_signature = sign_digest( sk, digest, pq_key );
   auto sig = class_sk.sign_compact( digest );
    std::vector<char> class_sig_data( sig.data(), sig.data() + 65 );

    // Create hybrid signature: [classical][PQ]
    std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
    std::copy( class_sig_data.begin(), class_sig_data.end(), hybrid_sig.begin() );
    std::copy( pq_signature.begin(), pq_signature.end(), hybrid_sig.begin() + 65 );

    // Create signature store with hybrid signature only
    // (hybrid already contains the PQ signature)
    graphene::protocol::pq_signature_store store;
    store.add( graphene::protocol::pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   // Create and-hybrid authority: classical weight 1 + PQ weight 1, threshold 2
   // Neither alone suffices, combined they do
   graphene::protocol::authority auth;
   auth.set_weight_threshold(2);
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   // Verify authority should pass with BOTH classical and PQ signatures
   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> class_sigs{ class_pk };
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_NO_THROW(
      graphene::protocol::verify_authority(
         ops, class_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ) );
}

//------------------------------------------------------------------------------
// Test 10: Hybrid with tampered classical leg rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( hybrid_tampered_classical_leg_rejected )
{
   auto sk = make_test_private_key( "hybrid-tampered-classical-seed" );
   auto pq_key = make_test_pq_key( sk );
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   fc::sha256 digest = fc::sha256::hash( "hybrid-tampered-classical-test" );
   std::vector<char> pq_signature = sign_digest( sk, digest, pq_key );
   auto sig = class_sk.sign_compact( digest );
    std::vector<char> class_sig_data( sig.data(), sig.data() + 65 );

   // Corrupt the classical signature
   class_sig_data[0] ^= 0xff;

   // Create hybrid signature with corrupted classical leg
   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::copy( class_sig_data.begin(), class_sig_data.end(), hybrid_sig.begin() );
   std::copy( pq_signature.begin(), pq_signature.end(), hybrid_sig.begin() + 65 );

   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   // Create and-hybrid authority: threshold 2, both legs required
   graphene::protocol::authority auth;
   auth.set_weight_threshold(2);
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> class_sigs{ class_pk };
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, class_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 11: Hybrid with tampered PQ leg rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( hybrid_tampered_pq_leg_rejected )
{
   auto sk = make_test_private_key( "hybrid-tampered-pq-seed" );
   auto pq_key = make_test_pq_key( sk );
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   fc::sha256 digest = fc::sha256::hash( "hybrid-tampered-pq-test" );
   std::vector<char> pq_signature = sign_digest( sk, digest, pq_key );
   auto sig = class_sk.sign_compact( digest );
    std::vector<char> class_sig_data( sig.data(), sig.data() + 65 );

   // Corrupt the PQ signature
   pq_signature[0] ^= 0xff;

   // Create hybrid signature with corrupted PQ leg
   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::copy( class_sig_data.begin(), class_sig_data.end(), hybrid_sig.begin() );
   std::copy( pq_signature.begin(), pq_signature.end(), hybrid_sig.begin() + 65 );

   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   graphene::protocol::authority auth;
   auth.set_weight_threshold(2);
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> class_sigs{ class_pk };
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, class_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 12: PQ key absent from authority rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_key_absent_from_authority_rejected )
{
   auto sk = make_test_private_key( "pq-key-absent-seed" );
   auto pq_key = make_test_pq_key( sk );

   fc::sha256 digest = fc::sha256::hash( "pq-key-absent-test" );
   std::vector<char> signature = sign_digest( sk, digest, pq_key );

   // Store has signature from key1
   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), signature ) );

   // Authority has a DIFFERENT key
   auto sk2 = make_test_private_key( "different-authority-key-seed" );
   auto pq_key2 = make_test_pq_key( sk2 );

   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   auth.pq_key_auths.value[ pq_key2 ] = 1;

   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}

//------------------------------------------------------------------------------
// Test 13: Wrong-length envelope rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( wrong_length_envelope_rejected )
{
   auto sk = make_test_private_key( "wrong-length-seed" );
   auto pq_key = make_test_pq_key( sk );

   fc::sha256 digest = fc::sha256::hash( "wrong-length-test" );
   std::vector<char> signature = sign_digest( sk, digest, pq_key );

   // Truncate signature to wrong length
   signature.resize( 100 );

   graphene::protocol::pq_signature_store store;
   store.add( graphene::protocol::pq_signature_type( 0, pq_key.key_id(), signature ) );

   graphene::protocol::authority auth;
   auth.set_weight_threshold(1);
   auth.pq_key_auths.value[ pq_key ] = 1;

   graphene::protocol::account_update_operation op;
   op.account = graphene::protocol::account_id_type( 1 );
   std::vector<graphene::protocol::operation> ops{ op };

   graphene::protocol::custom_authority_lookup get_custom =
      []( graphene::protocol::account_id_type, const graphene::protocol::operation&,
          graphene::protocol::rejected_predicate_map* )
      { return std::vector<graphene::protocol::authority>(); };

   auto get_active = [&auth]( graphene::protocol::account_id_type )
      -> const graphene::protocol::authority* { return &auth; };
   auto get_owner = get_active;
   fc::flat_set<graphene::protocol::public_key_type> empty_sigs;
   fc::flat_set<graphene::protocol::account_id_type> empty_approvals;

   BOOST_CHECK_THROW(
      graphene::protocol::verify_authority(
         ops, empty_sigs, get_active, get_owner, get_custom,
         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, false,
         empty_approvals, empty_approvals, &store, digest ),
      fc::exception );
}
