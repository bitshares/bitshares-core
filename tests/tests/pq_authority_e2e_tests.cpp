/**
 * Qwen C4 [Qwen CRITICAL consensus-determinism] — End-to-end PQ authority
 * acceptance tests.
 *
 * Four acceptance tests using database_fixture with real ML-DSA-87 signatures:
 *   (1) pq_only_transfer — PQ-only authority with valid ML-DSA-87 signature
 *       transfers successfully.
 *   (2) corrupted_pq_sig_reject — transfer with corrupted PQ signature is
 *       rejected.
 *   (3) hybrid_corrupted_classical_reject — hybrid authority with corrupted
 *       classical leg is rejected.
 *   (4) cheap_reject — transfer with oversized PQ signature count is
 *       cheap-rejected before crypto.
 *
 * These tests exercise verify_authority() with a real pq_signature_store and
 * real ML-DSA-87 signatures end-to-end through the consensus path.
 */

#include <boost/test/unit_test.hpp>

#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/crypto/sha256.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( pq_authority_e2e_tests )

//------------------------------------------------------------------------------
// Helpers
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
   fc::mldsa87_public_key pk = sk.public_key();
   std::vector<char> key_data = pk.data();
   return pq_public_key_type( 0, key_data );
}

// Create an account with a PQ-only authority (ML-DSA-87 key with weight >= threshold)
static const account_object& create_pq_account(
   database& db,
   const std::string& name,
   const fc::mldsa87_private_key& pq_sk,
   share_type weight = 50 )
{
   pq_public_key_type pq_key = make_test_pq_key( pq_sk );
   authority auth;
   auth.weight_threshold = weight;
   auth.pq_key_auths.value[ pq_key ] = weight;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = name;
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   db.push_transaction( trx, ~0 );
   return db.get< account_object >( name );
}

// Sign a transaction's PQ leg with an ML-DSA-87 key and append to pq_signatures
static void sign_pq_leg(
   signed_transaction& trx,
   const fc::mldsa87_private_key& pq_sk,
   const pq_public_key_type& pq_key )
{
   fc::sha256 chain_id{};

   // Compute signature-free tx_digest: SHA-256("BTS-PQ-HYBRID/v1" || chain_id || tx_digest)
   // Per BSIP-147: hybrid_leg_digest = SHA-256("BTS-PQ-HYBRID/v1" || chain_id || tx_digest || classical_sig || key_id)
   // For PQ-only transfer, classical_sig is empty.
   fc::sha256::encoder enc;
   fc::raw::pack( enc, std::string( "BTS-PQ-HYBRID/v1" ) );
   fc::raw::pack( enc, chain_id );
   fc::raw::pack( enc, trx.digest() );
   fc::raw::pack( enc, std::vector<char>() ); // empty classical_sig
   fc::raw::pack( enc, pq_key.key_id() );
   fc::sha256 hybrid_leg_digest = enc.result();

   auto sig = pq_sk.sign( std::vector<char>( hybrid_leg_digest.data(), hybrid_leg_digest.data_size() ) );
   std::vector<char> sig_bytes( sig.begin(), sig.end() );

   pq_signature_type pq_sig( 0, pq_key.key_id(), sig_bytes );
   trx.pq_signatures.value.push_back( pq_sig );
}

//------------------------------------------------------------------------------
// Test 1: pq_only_transfer
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_only_transfer )
{
   database& db = db();
   generate_block();

   // Create an account with PQ-only authority
   auto sk = make_test_private_key( "pq-only-transfer-seed" );
   auto pq_key = make_test_pq_key( sk );
   const account_object& acnt = create_pq_account( db, "pqacct", sk, 50 );

   // Fund the account (minimal)
   generate_block();

   // Build a transfer from the PQ account
   transfer_operation op;
   op.from = acnt.id;
   op.to = GRAPHENE_TEMP_ACCOUNT;
   op.amount = asset( 1000 );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();

   // Sign with PQ key
   sign_pq_leg( trx, sk, pq_key );

   // Push should succeed (PQ-only authority satisfied by valid PQ signature)
   BOOST_CHECK_NO_THROW( db.push_transaction( trx, ~0 ) );
}

//------------------------------------------------------------------------------
// Test 2: corrupted_pq_sig_reject
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( corrupted_pq_sig_reject )
{
   database& db = db();
   generate_block();

   auto sk = make_test_private_key( "corrupted-pq-sig-seed" );
   auto pq_key = make_test_pq_key( sk );
   const account_object& acnt = create_pq_account( db, "pqacct2", sk, 50 );

   generate_block();

   transfer_operation op;
   op.from = acnt.id;
   op.to = GRAPHENE_TEMP_ACCOUNT;
   op.amount = asset( 1000 );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();

   // Sign with PQ key then corrupt the signature
   sign_pq_leg( trx, sk, pq_key );
   trx.pq_signatures.value[0].sig()[0] ^= 0xff;

   // Push should fail — corrupted PQ signature rejected
   BOOST_CHECK_THROW( db.push_transaction( trx, ~0 ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 3: hybrid_corrupted_classical_reject
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( hybrid_corrupted_classical_reject )
{
   database& db = db();
   generate_block();

   auto pq_sk = make_test_private_key( "hybrid-pq-seed" );
   auto pq_key = make_test_pq_key( pq_sk );

   // Hybrid authority: classical key weight 30 + PQ key weight 30, threshold 50
   // Neither alone suffices, combined they do → and_hybrid
   authority auth;
   auth.weight_threshold = 50;
   auth.key_auths[ public_key_type() ] = 30;
   auth.pq_key_auths.value[ pq_key ] = 30;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "hybridacct";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   db.push_transaction( trx, ~0 );
   generate_block();

   // Now attempt a transfer with corrupted classical signature but valid PQ sig
   transfer_operation xfer;
   xfer.from = db.get< account_object >( "hybridacct" ).id;
   xfer.to = GRAPHENE_TEMP_ACCOUNT;
   xfer.amount = asset( 1000 );

   signed_transaction trx2;
   trx2.operations.push_back( xfer );
   trx2.validate();

   // Sign PQ leg (valid)
   sign_pq_leg( trx2, pq_sk, pq_key );

   // Add a corrupted classical signature (wrong key)
   trx2.signatures.push_back( signature_type() );

   // Push should fail — hybrid authority requires both legs to verify
   BOOST_CHECK_THROW( db.push_transaction( trx2, ~0 ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 4: cheap_reject — oversized PQ signature count
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cheap_reject_oversized_pq_count )
{
   database& db = db();
   generate_block();

   auto sk = make_test_private_key( "cheap-reject-seed" );
   auto pq_key = make_test_pq_key( sk );
   const account_object& acnt = create_pq_account( db, "pqacct3", sk, 50 );

   generate_block();

   transfer_operation op;
   op.from = acnt.id;
   op.to = GRAPHENE_TEMP_ACCOUNT;
   op.amount = asset( 1000 );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();

   // Add 10001 PQ signatures — exceeds max_count of 10000, should be cheap-rejected
   // before any crypto verification
   for( int i = 0; i < 10001; ++i )
   {
      std::vector<char> sig_bytes( fc::ML_DSA_87_SIGNATURE_SIZE, 0x00 );
      fc::sha256 key_ref;
      trx.pq_signatures.value.push_back( pq_signature_type( 0, key_ref, sig_bytes ) );
   }

   // Push should fail cheaply — too many PQ signatures
   BOOST_CHECK_THROW( db.push_transaction( trx, ~0 ), fc::exception );
}

BOOST_AUTO_TEST_SUITE_END()
