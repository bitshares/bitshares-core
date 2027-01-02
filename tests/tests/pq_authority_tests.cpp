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
#include <cstring>
#include <functional>

using namespace graphene::chain;
using namespace graphene::protocol;
using namespace fc;

//------------------------------------------------------------------------------
// Task 2.3: Authority Checking over pq_key_auths
//
// R14-02 / R14-11: these tests must not feed the verifier its own input. They
// sign the production BSIP-147 per-key message derived from the transaction
// itself (transaction::pq_leg_digest) and verify through the production entry
// point signed_transaction::verify_authority, which recomputes the digest.
//------------------------------------------------------------------------------

// Fixed chain id: these are pure protocol tests with no database fixture.
static const chain_id_type test_chain_id = fc::sha256::hash( std::string( "g01-pq-authority-tests" ) );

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

// BSIP-147 per-key message, derived from the production PQ-leg digest:
// SHA-256(transaction::pq_leg_digest(chain_id) || key_id).
inline fc::sha256 per_key_message( const signed_transaction& trx, const pq_public_key_type& key )
{
   fc::sha256::encoder enc;
   fc::raw::pack( enc, trx.pq_leg_digest( test_chain_id ) );
   fc::raw::pack( enc, key.key_id() );
   return enc.result();
}

// Sign a transaction's PQ leg with the ML-DSA-87 private key.
inline std::vector<char> sign_pq_leg( const fc::mldsa87_private_key& sk,
                                     const signed_transaction& trx,
                                     const pq_public_key_type& key )
{
   fc::sha256 digest = per_key_message( trx, key );
   std::vector<char> msg( digest.data(), digest.data() + digest.data_size() );
   return sk.sign( msg );
}

// Production verifier entry point: signed_transaction::verify_authority
// recomputes the PQ-leg digest from the transaction, exactly as a node does.
inline void verify_trx_authority( const signed_transaction& trx,
                                 const std::function<const authority*(account_id_type)>& get_active,
                                 const std::function<const authority*(account_id_type)>& get_owner,
                                 const pq_signature_store* store )
{
   custom_authority_lookup get_custom =
      []( account_id_type, const operation&, rejected_predicate_map* )
      { return std::vector<authority>(); };
   trx.verify_authority( test_chain_id, get_active, get_owner, get_custom,
                         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, store );
}

// Hybrid PQ leg digest, mirroring the verifier's construction in
// pq_signature_store::hybrid_leg_digest:
// SHA-384("BTS-PQ-HYBRID/v1" || chain_id || tx_digest || classical_sig || key_id).
// BLOCKER-3: must match the canonical construction in pq_authorization.cpp.
// Uses raw e.write() (no size prefixes) to match pq_authorization.cpp exactly.
inline fc::sha256 hybrid_pq_leg_message( const signed_transaction& trx,
                                        const std::vector<char>& classical_sig,
                                        const pq_public_key_type& key )
{
   static const char domain[] = "BTS-PQ-HYBRID/v1";
   fc::sha384::encoder enc;
   enc.write( domain, static_cast<uint32_t>( sizeof( domain ) - 1 ) );
   enc.write( test_chain_id.data(), fc::sha256::data_size() );
   enc.write( trx.sig_digest( test_chain_id ).data(), fc::sha256::data_size() );
   enc.write( classical_sig.data(), classical_sig.size() );
   enc.write( key.key_id().data(), fc::sha256::data_size() );
   fc::sha384 full = enc.result();
   fc::sha256 out;
   std::memcpy( out.data(), full.data(), 32 );
   return out;
}

//------------------------------------------------------------------------------
// Test 1: PQ-only authority with valid ML-DSA-87 signature passes
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_only_account_transfers )
{
   auto sk = make_test_private_key( "pq-only-transfer-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.set_weight_threshold( 1 );
   auth.pq_key_auths.value[ pq_key ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   pq_signature_store store;
   store.add( pq_signature_type( 0, pq_key.key_id(), sign_pq_leg( sk, trx, pq_key ) ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_NO_THROW( verify_trx_authority( trx, get_active, get_owner, &store ) );
}

//------------------------------------------------------------------------------
// Test 2: Hybrid signature with wrong PQ leg rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( hybrid_wrong_pq_leg_rejected )
{
   auto sk = make_test_private_key( "hybrid-pq-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.set_weight_threshold( 1 );
   auth.pq_key_auths.value[ pq_key ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   std::vector<char> signature = sign_pq_leg( sk, trx, pq_key );
   signature[0] ^= 0xff; // corrupt the PQ leg

   // Hybrid envelope: [65-byte classical][4627-byte ML-DSA-87]
   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::fill( hybrid_sig.begin(), hybrid_sig.begin() + 65, char( 0 ) );
   std::copy( signature.begin(), signature.end(), hybrid_sig.begin() + 65 );

   pq_signature_store store;
   store.add( pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 3: PQ key not in authority rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_key_not_in_authority_rejected )
{
   auto sk = make_test_private_key( "pq-key-not-in-auth-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Authority holds a DIFFERENT key.
   auto sk2 = make_test_private_key( "different-key-seed" );
   auto pq_key2 = make_test_pq_key( sk2 );

   authority auth;
   auth.set_weight_threshold( 1 );
   auth.pq_key_auths.value[ pq_key2 ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   pq_signature_store store;
   store.add( pq_signature_type( 0, pq_key.key_id(), sign_pq_leg( sk, trx, pq_key ) ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 4: PQ signature doesn't satisfy classical key auth
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_sig_does_not_satisfy_classical_slot )
{
   auto sk = make_test_private_key( "pq-sig-classical-slot-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Classical-only authority (no PQ key auths).
   authority auth;
   auth.set_weight_threshold( 1 );
   auth.key_auths[ public_key_type() ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   pq_signature_store store;
   store.add( pq_signature_type( 0, pq_key.key_id(), sign_pq_leg( sk, trx, pq_key ) ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 5: Mixed authority with classical alone accepted (pre-sunset)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( mixed_authority_classical_alone_accepted_flagged )
{
   auto sk = make_test_private_key( "mixed-auth-seed" );
   auto pq_key = make_test_pq_key( sk );

   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   // Mixed authority: classical weight 1 + PQ weight 1, threshold 1.
   authority auth;
   auth.set_weight_threshold( 1 );
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.sign( class_sk, test_chain_id ); // production classical signing path

   pq_signature_store empty_pq_store;

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_NO_THROW( verify_trx_authority( trx, get_active, get_owner, &empty_pq_store ) );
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

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   // Positive control: matching tag 0 key accepts the signature.
   pq_public_key_type ml_key( 0, pk_data );
   pq_signature_store ok_store;
   ok_store.add( pq_signature_type( 0, ml_key.key_id(), sign_pq_leg( sk, trx, ml_key ) ) );
   authority ok_auth;
   ok_auth.weight_threshold = 1;
   ok_auth.pq_key_auths.value[ ml_key ] = 1;
   auto get_ok_active = [&ok_auth]( account_id_type ) -> const authority* { return &ok_auth; };
   auto get_ok_owner = get_ok_active;
   BOOST_CHECK_NO_THROW( verify_trx_authority( trx, get_ok_active, get_ok_owner, &ok_store ) );

   // Mismatched key type: same ML-DSA-87 key bytes labelled tag 2 (SLH-DSA).
   pq_public_key_type wrong_type_key( 2, pk_data );
   pq_signature_store bad_store;
   bad_store.add( pq_signature_type( 0, wrong_type_key.key_id(), sign_pq_leg( sk, trx, wrong_type_key ) ) );
   authority bad_auth;
   bad_auth.weight_threshold = 1;
   bad_auth.pq_key_auths.value[ wrong_type_key ] = 1;
   auto get_bad_active = [&bad_auth]( account_id_type ) -> const authority* { return &bad_auth; };
   auto get_bad_owner = get_bad_active;
   BOOST_CHECK_THROW( verify_trx_authority( trx, get_bad_active, get_bad_owner, &bad_store ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 7: Reserved/agility PQ signature tags rejected (AD-10-005)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_authority_rejects_reserved_and_agility_tags )
{
   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   // Tag 1: ML-DSA-65 (reserved, never accept) - rejected at store boundary
   {
      std::array<unsigned char, 32> seed{};
      for( size_t i = 0; i < seed.size(); ++i )
         seed[i] = static_cast<unsigned char>( i + 1 );
      fc::mldsa87_private_key sk = fc::mldsa87_private_key::from_seed( seed );
      fc::mldsa87_public_key pk = sk.public_key();
      const std::vector<char>& pk_data = pk.data();

      pq_public_key_type ml_key( 0, pk_data );
      fc::sha256 msg_hash = per_key_message( trx, ml_key );
      std::vector<char> message( msg_hash.data(), msg_hash.data() + 32 );
      std::vector<char> signature = sk.sign( message );

      pq_public_key_type reserved_key( 1, pk_data );
      pq_signature_store store;
      BOOST_CHECK_THROW(
         store.add( pq_signature_type( 1, reserved_key.key_id(), signature ) ),
         fc::exception );
   }

   // Tag 2: SLH-DSA (agility slot, not used for account authority keys yet) -
   // accepted by the store but earns no weight during verification, so the
   // authority check fails due to insufficient weight.
   {
      std::vector<char> slhdsa_sig( 7856, 0x43 );
      slhdsa_sig[0] = 0x03; // SHA-256-128s parameter set

      pq_public_key_type agility_key( 2, std::vector<char>( 32, 0x55 ) );
      pq_signature_store store;
      store.add( pq_signature_type( 2, agility_key.key_id(), slhdsa_sig ) );

      authority auth;
      auth.weight_threshold = 1;
      auth.pq_key_auths.value[ agility_key ] = 1;

      auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
      auto get_owner = get_active;

      BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
   }
}

//------------------------------------------------------------------------------
// Test 8: PQ 2-of-3 multisig with real ML-DSA-87 keys
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_multisig_2_of_3 )
{
   auto sk1 = make_test_private_key( "pq-multisig-seed-1" );
   auto sk2 = make_test_private_key( "pq-multisig-seed-2" );
   auto sk3 = make_test_private_key( "pq-multisig-seed-3" );
   auto pq_key1 = make_test_pq_key( sk1 );
   auto pq_key2 = make_test_pq_key( sk2 );
   auto pq_key3 = make_test_pq_key( sk3 );

   // 2-of-3 PQ multisig, threshold 2.
   authority auth;
   auth.set_weight_threshold( 2 );
   auth.pq_key_auths.value[ pq_key1 ] = 1;
   auth.pq_key_auths.value[ pq_key2 ] = 1;
   auth.pq_key_auths.value[ pq_key3 ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   pq_signature_store store;
   store.add( pq_signature_type( 0, pq_key1.key_id(), sign_pq_leg( sk1, trx, pq_key1 ) ) );
   store.add( pq_signature_type( 0, pq_key2.key_id(), sign_pq_leg( sk2, trx, pq_key2 ) ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_NO_THROW( verify_trx_authority( trx, get_active, get_owner, &store ) );
}

//------------------------------------------------------------------------------
// Test 9: And-hybrid authority requiring both legs
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( and_hybrid_requires_both_legs )
{
   auto sk = make_test_private_key( "and-hybrid-pq-seed" );
   auto pq_key = make_test_pq_key( sk );

   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   // And-hybrid authority: classical weight 1 + PQ weight 1, threshold 2.
   authority auth;
   auth.set_weight_threshold( 2 );
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   // Production classical signature over the base-transaction digest.
   const signature_type& class_sig = trx.sign( class_sk, test_chain_id );
   std::vector<char> class_sig_data( class_sig.data(), class_sig.data() + 65 );

   // Hybrid PQ leg over the verifier's hybrid digest.
   fc::sha256 hyb_msg = hybrid_pq_leg_message( trx, class_sig_data, pq_key );
   std::vector<char> hyb_msg_bytes( hyb_msg.data(), hyb_msg.data() + 32 );
   std::vector<char> pq_signature = sk.sign( hyb_msg_bytes );

   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::copy( class_sig_data.begin(), class_sig_data.end(), hybrid_sig.begin() );
   std::copy( pq_signature.begin(), pq_signature.end(), hybrid_sig.begin() + 65 );

   pq_signature_store store;
   store.add( pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_NO_THROW( verify_trx_authority( trx, get_active, get_owner, &store ) );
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

   authority auth;
   auth.set_weight_threshold( 2 );
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   // Valid classical signature (satisfies the classical weight) ...
   const signature_type& class_sig = trx.sign( class_sk, test_chain_id );
   std::vector<char> valid_class_sig( class_sig.data(), class_sig.data() + 65 );
   // ... but the hybrid carries a corrupted classical leg.
   std::vector<char> corrupted_class_sig = valid_class_sig;
   corrupted_class_sig[0] ^= 0xff;

   fc::sha256 hyb_msg = hybrid_pq_leg_message( trx, corrupted_class_sig, pq_key );
   std::vector<char> hyb_msg_bytes( hyb_msg.data(), hyb_msg.data() + 32 );
   std::vector<char> pq_signature = sk.sign( hyb_msg_bytes );

   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::copy( corrupted_class_sig.begin(), corrupted_class_sig.end(), hybrid_sig.begin() );
   std::copy( pq_signature.begin(), pq_signature.end(), hybrid_sig.begin() + 65 );

   pq_signature_store store;
   store.add( pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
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

   authority auth;
   auth.set_weight_threshold( 2 );
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   const signature_type& class_sig = trx.sign( class_sk, test_chain_id );
   std::vector<char> class_sig_data( class_sig.data(), class_sig.data() + 65 );

   fc::sha256 hyb_msg = hybrid_pq_leg_message( trx, class_sig_data, pq_key );
   std::vector<char> hyb_msg_bytes( hyb_msg.data(), hyb_msg.data() + 32 );
   std::vector<char> pq_signature = sk.sign( hyb_msg_bytes );
   pq_signature[0] ^= 0xff; // corrupt the PQ leg

   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::copy( class_sig_data.begin(), class_sig_data.end(), hybrid_sig.begin() );
   std::copy( pq_signature.begin(), pq_signature.end(), hybrid_sig.begin() + 65 );

   pq_signature_store store;
   store.add( pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 12: PQ key absent from authority rejected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_key_absent_from_authority_rejected )
{
   auto sk = make_test_private_key( "pq-key-absent-seed" );
   auto pq_key = make_test_pq_key( sk );

   // Authority has a DIFFERENT key.
   auto sk2 = make_test_private_key( "different-authority-key-seed" );
   auto pq_key2 = make_test_pq_key( sk2 );

   authority auth;
   auth.set_weight_threshold( 1 );
   auth.pq_key_auths.value[ pq_key2 ] = 1;

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   pq_signature_store store;
   store.add( pq_signature_type( 0, pq_key.key_id(), sign_pq_leg( sk, trx, pq_key ) ) );

   auto get_active = [&auth]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( verify_trx_authority( trx, get_active, get_owner, &store ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 13: Wrong-length envelope rejected at the store boundary
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( wrong_length_envelope_rejected )
{
   auto sk = make_test_private_key( "wrong-length-seed" );
   auto pq_key = make_test_pq_key( sk );

   account_update_operation op;
   op.account = account_id_type( 1 );

   signed_transaction trx;
   trx.operations.push_back( op );

   std::vector<char> signature = sign_pq_leg( sk, trx, pq_key );
   signature.resize( 100 ); // wrong length for tag 0

   pq_signature_store store;
   BOOST_CHECK_THROW( store.add( pq_signature_type( 0, pq_key.key_id(), signature ) ),
                      fc::exception );
}
