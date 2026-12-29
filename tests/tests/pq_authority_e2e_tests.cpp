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
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/protocol/exceptions.hpp>  // for tx_legacy_sig_rejected
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/chain/database.hpp>  // for skip_nothing
#include <fc/crypto/sha384.hpp>
#include <fc/io/raw.hpp>

#include <cstring>
#include <functional>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::protocol;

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

// Sign a transaction's PQ leg with an ML-DSA-87 key and append to pq_signatures.
// The signed message is the BSIP-147 per-key message derived from the
// production PQ-leg digest: SHA-256(trx.pq_leg_digest(chain_id) || key_id).
static void sign_pq_leg(
   signed_transaction& trx,
   const chain_id_type& chain_id,
   const fc::mldsa87_private_key& pq_sk,
   const pq_public_key_type& pq_key )
{
   fc::sha256::encoder enc;
   fc::raw::pack( enc, trx.pq_leg_digest( chain_id ) );
   fc::raw::pack( enc, pq_key.key_id() );
   fc::sha256 per_key_digest = enc.result();

   std::vector<char> msg( per_key_digest.data(), per_key_digest.data() + per_key_digest.data_size() );
   std::vector<char> sig = pq_sk.sign( msg );
   pq_signature_type pq_sig( 0, pq_key.key_id(), sig );
   trx.pq_signatures.value.push_back( pq_sig );
}

// Hybrid PQ-leg message, mirroring check_authority() / pq_signature_store::hybrid_leg_digest()
// in transaction.cpp:
// SHA-384("BTS-PQ-HYBRID/v1" || chain_id || sig_digest || classical_sig || key_id),
// truncated to the first 32 bytes for ML-DSA-87.
// Uses raw e.write() (no fc::raw::pack size prefixes) and sig_digest (not pq_leg_digest)
// so the per-key digest matches exactly what the verifier recomputes.
static fc::sha256 hybrid_pq_leg_message( const signed_transaction& trx,
                                        const chain_id_type& chain_id,
                                        const std::vector<char>& classical_sig,
                                        const pq_public_key_type& pq_key )
{
   static const char domain[] = "BTS-PQ-HYBRID/v1";
   fc::sha384::encoder enc;
   enc.write( domain, static_cast<uint32_t>( sizeof( domain ) - 1 ) );
   enc.write( chain_id.data(), fc::sha256::data_size() );
   enc.write( trx.sig_digest( chain_id ).data(), fc::sha256::data_size() );
   enc.write( classical_sig.data(), static_cast<uint32_t>( classical_sig.size() ) );
   enc.write( pq_key.key_id().data(), fc::sha256::data_size() );
   fc::sha384 full = enc.result();
   fc::sha256 out;
   std::memcpy( out.data(), full.data(), 32 );
   return out;
}

// Create an account whose active+owner authority is @p auth, using the
// temporary account as registrar (same pattern as the round-trip tests below).
// Returns the typed id of the created account.
static account_id_type create_pq_account( database_fixture& fixture,
                                          const std::string& name,
                                          const authority& auth )
{
   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = name;
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = fixture.db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   fixture.db.push_transaction( trx, database::skip_nothing );

   const auto& idx = fixture.db.get_index_type< account_index >().indices().get< by_name >();
   auto itr = idx.find( name );
   BOOST_REQUIRE( itr != idx.end() );
   return itr->get_id();
}

// A transfer from @p from, with a valid expiration and nothing signed yet.
static signed_transaction make_transfer( database_fixture& fixture, account_id_type from )
{
   transfer_operation op;
   op.from = from;
   op.to = account_id_type();
   op.amount = asset( 1000 );
   op.memo = fc::optional<memo_data>();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = fixture.db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   return trx;
}

static custom_authority_lookup no_custom_authorities()
{
   return []( account_id_type, const operation&, rejected_predicate_map* )
          { return std::vector<authority>(); };
}

//------------------------------------------------------------------------------
// R14-02 / R14-11: block pre-verifier verifies the production per-key message
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( pq_preverifier_accepts_production_per_key_message, database_fixture )
{
   generate_block();

   auto sk = make_test_private_key( "g01-preverify-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   const account_id_type acnt = create_pq_account( *this, "pqpreverify", auth );
   generate_block();

   signed_transaction xfer_trx = make_transfer( *this, acnt );
   sign_pq_leg( xfer_trx, db.get_chain_id(), sk, pq_key );

   // PQ pre-verification only runs when PQ serialization is active.
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
   } );

   precomputable_transaction ptx( xfer_trx );
   // Before the fix the pre-verifier checked SHA-256(chain_id || pack(full
   // signed_transaction)), which contains the signature being verified, so this
   // valid BSIP-147 signature was rejected here.
   BOOST_CHECK_NO_THROW( db.precompute_parallel( ptx ).wait() );
}

//------------------------------------------------------------------------------
// R14-02 / R14-11: hybrid classical leg is verified against sig_digest
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( hybrid_classical_leg_verifies_under_current_format, database_fixture )
{
   generate_block();

   auto pq_sk = make_test_private_key( "g01-hybrid-full-digest" );
   auto pq_key = make_test_pq_key( pq_sk );
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   authority auth;
   auth.weight_threshold = 1;
   auth.key_auths[ class_pk ] = 1;
   auth.pq_key_auths.value[ pq_key ] = 1;

   const account_id_type acnt = create_pq_account( *this, "hybridfull", auth );
   generate_block();

   signed_transaction xfer_trx = make_transfer( *this, acnt );

   // Classical leg over the base-transaction digest, taken before the PQ
   // signatures exist. The const overload does not append a signature.
   const signed_transaction& const_trx = xfer_trx;
   signature_type class_sig = const_trx.sign( class_sk, db.get_chain_id() );
   std::vector<char> class_sig_data( class_sig.data(), class_sig.data() + 65 );

   fc::sha256 hyb_msg = hybrid_pq_leg_message( xfer_trx, db.get_chain_id(), class_sig_data, pq_key );
   std::vector<char> hyb_msg_bytes( hyb_msg.data(), hyb_msg.data() + 32 );
   std::vector<char> pq_sig = pq_sk.sign( hyb_msg_bytes );

   std::vector<char> hybrid_sig( fc::HYBRID_SIGNATURE_SIZE );
   std::copy( class_sig_data.begin(), class_sig_data.end(), hybrid_sig.begin() );
   std::copy( pq_sig.begin(), pq_sig.end(), hybrid_sig.begin() + 65 );

   pq_signature_store store;
   store.add( pq_signature_type( 3, pq_key.key_id(), hybrid_sig ) );

   auto get_active = [this]( account_id_type id ){ return &id( db ).active; };
   auto get_owner  = [this]( account_id_type id ){ return &id( db ).owner; };

   // Block application verifies under the current serialization format. The
   // old _full_tx_digest packed the full signed_transaction (including
   // pq_signatures) under the ambient format, so the classical leg could never
   // recover the signing key here.
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   BOOST_CHECK_NO_THROW( xfer_trx.verify_authority(
      db.get_chain_id(), get_active, get_owner, no_custom_authorities(),
      false, false, db.get_global_properties().parameters.max_authority_depth, &store ) );
}

//------------------------------------------------------------------------------
// Test 1: pq_only_transfer
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( pq_only_transfer, database_fixture )
{
   generate_block();

   // Create an account with PQ-only authority
   auto sk = make_test_private_key( "pq-only-transfer-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "pqacct";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   // Build a transfer from the PQ account
   const auto& aidx = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "pqacct" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   const auto& acnt = *acnt_itr;
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move(xfer_op) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   // Sign with PQ key
   sign_pq_leg( xfer_trx, db.get_chain_id(), sk, pq_key );

   // Push: authority should pass (valid PQ signature). May fail on insufficient
   // balance but NOT on authority verification.
   bool authority_ok = false;
   try {
      db.push_transaction( xfer_trx, database::skip_nothing );
      authority_ok = true;
   } catch( const fc::exception& e ) {
      std::string msg = e.to_detail_string();
      // Authority failures mention "authority" or "missing"; balance errors don't
      authority_ok = (msg.find( "authority" ) == std::string::npos &&
                      msg.find( "missing" ) == std::string::npos);
   }
   BOOST_CHECK( authority_ok );
}

//------------------------------------------------------------------------------
// Test 2: corrupted_pq_sig_reject
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( corrupted_pq_sig_reject, database_fixture )
{
   generate_block();

   auto sk = make_test_private_key( "corrupted-pq-sig-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "pqacct2";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   const auto& aidx = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "pqacct2" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   const auto& acnt = *acnt_itr;
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move(xfer_op) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   // Sign with PQ key then corrupt the signature
   sign_pq_leg( xfer_trx, db.get_chain_id(), sk, pq_key );
   auto corrupted_sig = xfer_trx.pq_signatures.value[0].sig();
   corrupted_sig[0] ^= 0xff;
   xfer_trx.pq_signatures.value[0] = pq_signature_type( 0, xfer_trx.pq_signatures.value[0].key_ref(), corrupted_sig );

   // Push should fail — corrupted PQ signature rejected by authority check
   BOOST_CHECK_THROW( db.push_transaction( xfer_trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 3: hybrid_corrupted_classical_reject
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( hybrid_corrupted_classical_reject, database_fixture )
{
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
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   // Now attempt a transfer with corrupted classical signature but valid PQ sig
   const auto& aidx2 = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr2 = aidx2.find( "hybridacct" );
   BOOST_REQUIRE( acnt_itr2 != aidx2.end() );
   const auto& acnt = *acnt_itr2;
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move(xfer_op) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   // Sign PQ leg (valid)
   sign_pq_leg( xfer_trx, db.get_chain_id(), pq_sk, pq_key );

   // Add a corrupted classical signature (empty sig)
   xfer_trx.signatures.push_back( signature_type() );

   // Push should fail — hybrid authority requires both legs to verify
   BOOST_CHECK_THROW( db.push_transaction( xfer_trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// Test 4: cheap_reject — oversized PQ signature count
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( cheap_reject_oversized_pq_count, database_fixture )
{
   generate_block();

   auto sk = make_test_private_key( "cheap-reject-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "pqacct3";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   const auto& aidx3 = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr3 = aidx3.find( "pqacct3" );
   BOOST_REQUIRE( acnt_itr3 != aidx3.end() );
   const auto& acnt = *acnt_itr3;
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>(); // explicit default to avoid constexpr issues

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move(xfer_op) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   // Add 10001 PQ signatures — exceeds max_count of 10000, should be
   // cheap-rejected before any crypto verification
   for( int i = 0; i < 10001; ++i )
   {
      std::vector<char> sig_bytes( fc::ML_DSA_87_SIGNATURE_SIZE, 0x00 );
      fc::sha256 key_ref;
      xfer_trx.pq_signatures.value.push_back( pq_signature_type( 0, key_ref, sig_bytes ) );
   }

   // Push should fail cheaply — too many PQ signatures
   BOOST_CHECK_THROW( db.push_transaction( xfer_trx, database::skip_nothing ), fc::exception );
}

//------------------------------------------------------------------------------
// R14-03 / PLAN I2: state hash commits object contents, not just object ids
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( state_hash_commits_object_contents, database_fixture )
{
   generate_block();
   const account_object& acct = create_account(
      "statehashacct", generate_private_key( "statehashacct" ).get_public_key() );

   const fc::sha256 before = db.compute_state_hash();
   // Content-only change: the object id is untouched.
   db.modify( acct, []( account_object& a ) { a.options.commitment_mode.value = 7; } );
   const fc::sha256 after = db.compute_state_hash();

   // Packing the base object writes only the id, so before the fix these were
   // equal. pack_state commits the contents.
   BOOST_CHECK( before != after );
}

//------------------------------------------------------------------------------
// R14-03 / PLAN I2: PQ block production waits the ten-minute acceptance delay
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( pq_block_anchor_waits_for_acceptance_delay, database_fixture )
{
   generate_block();

   // Activate PQ serialization for the next block, just now: the anchor must
   // not be emitted until ten minutes after activation (Spec §10.2).
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.parameters.extensions.value.pq_activation_block_num = db.head_block_num() + 1;
      p.pq_activation_height = db.head_block_num() + 1;
      p.pq_activation_time = db.head_block_time().sec_since_epoch();
   } );

   auto pq_sk = make_test_private_key( "g01-block-anchor-delay" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) { w.pq_signing_key = pq_key; } );

   // skip_witness_signature is NOT set: the producer validates its own block,
   // so producer and validator must agree on the state hash.
   signed_block blk = db.generate_block( db.get_slot_time( 1 ), wid, init_account_priv_key, pq_sk,
                                        database::skip_undo_history_check );
   db.clear_pending();

   // Before the fix the PQ-signing path emitted the anchor immediately.
   BOOST_CHECK( blk.state_anchor.value == fc::sha256() );
}

//------------------------------------------------------------------------------
// R14-03 / PLAN I2: producer and validator hash the same pre-block state
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( pq_block_anchor_matches_validator_state, database_fixture )
{
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.parameters.extensions.value.pq_activation_block_num = db.head_block_num() + 1;
      p.pq_activation_height = db.head_block_num() + 1;
      // Activation more than ten minutes ago: the delay has elapsed.
      p.pq_activation_time = db.head_block_time().sec_since_epoch() - 700;
   } );

   auto pq_sk = make_test_private_key( "g01-block-anchor-state" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) {
      w.signing_key = init_account_priv_key.get_public_key();
      w.pq_signing_key = pq_key;
   } );

   const fc::sha256 expected = db.compute_state_hash();
   // Before the fix the producer mutated the global properties before pushing
   // its own block, so the validator recomputed a different hash and rejected
   // it (or the block carried a stale re-emitted anchor).
   signed_block blk = db.generate_block( db.get_slot_time( 1 ), wid, init_account_priv_key, pq_sk,
                                        database::skip_undo_history_check | database::skip_witness_signature );
   db.clear_pending();

   BOOST_CHECK( blk.state_anchor.value == expected );
   // The anchor is recorded from the applied block, on producer and validator
   // alike, so it becomes part of the next block's pre-state.
   BOOST_CHECK( db.get_global_properties().pq_state_anchor == expected );
   BOOST_CHECK( db.get_global_properties().pq_state_anchor_emitted );

   // Next block commits a fresh anchor over the updated state (not a stale
   // re-emission of the stored value).
   const fc::sha256 next_expected = db.compute_state_hash();
   BOOST_CHECK( next_expected != expected );
   signed_block blk2 = db.generate_block( db.get_slot_time( 1 ), wid, init_account_priv_key, pq_sk,
                                         database::skip_undo_history_check | database::skip_witness_signature );
   db.clear_pending();
   BOOST_CHECK( blk2.state_anchor.value == next_expected );
}

//------------------------------------------------------------------------------
// GOV-6: post-sunset, require a cryptographically verified PQ signature
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( sunset_rejects_legacy_only_tx_post_deadline, database_fixture )
{
   generate_block();

   // Create an account with classical-only authority BEFORE sunset is active.
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();
   authority auth;
   auth.weight_threshold = 1;
   auth.key_auths[ class_pk ] = 1;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "sunsetclassic";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   const auto& aidx = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "sunsetclassic" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   const auto& acnt = *acnt_itr;

   // Now activate PQ emergency sunset with a deadline in the past.
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_emergency_sunset = true;
      p.parameters.extensions.value.pq_authority_deadline =
         db.head_block_time().sec_since_epoch() - 100;
   });

   // Legacy-only transfer signed with the classical key.
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move( xfer_op ) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();
   xfer_trx.sign( class_sk, db.get_chain_id() );

   // Post-sunset: legacy-only signatures are rejected even though the
   // classical signature is valid — at least one verified PQ signature is
   // required (GOV-6).
   BOOST_CHECK_THROW( db.push_transaction( xfer_trx, database::skip_nothing ),
                      tx_legacy_sig_rejected );
}

//------------------------------------------------------------------------------
// GOV-6: post-sunset, a verified-PQ transfer is accepted
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( sunset_accepts_verified_pq_tx_post_deadline, database_fixture )
{
   generate_block();

   // Create an account with PQ-only authority BEFORE sunset is active.
   auto pq_sk = make_test_private_key( "g01-sunset-pq" );
   auto pq_key = make_test_pq_key( pq_sk );

   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "sunsetpq";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   const auto& aidx = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "sunsetpq" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   const auto& acnt = *acnt_itr;

   // Now activate PQ emergency sunset with a deadline in the past.
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_emergency_sunset = true;
      p.parameters.extensions.value.pq_authority_deadline =
         db.head_block_time().sec_since_epoch() - 100;
   });

   // PQ-signed transfer.
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move( xfer_op ) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   sign_pq_leg( xfer_trx, db.get_chain_id(), pq_sk, pq_key );

   // Post-sunset: a verified PQ signature satisfies the sunset guard. The
   // push may fail on insufficient balance, but not on authority/sunset.
   bool authority_ok = false;
   try {
      db.push_transaction( xfer_trx, database::skip_nothing );
      authority_ok = true;
   } catch( const fc::exception& e ) {
      std::string msg = e.to_detail_string();
      authority_ok = (msg.find( "authority" ) == std::string::npos &&
                      msg.find( "missing" ) == std::string::npos &&
                      msg.find( "legacy" ) == std::string::npos);
   }
   BOOST_CHECK( authority_ok );
}

//------------------------------------------------------------------------------
// GOV-21: PQ precompute benchmark — measure PQ verification latency
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( pq_precompute_benchmark, database_fixture )
{
   generate_block();

   // Activate PQ serialization so precompute_parallel runs the PQ verifier.
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
   });

   // Create ML-DSA-87 keys for a multisig authority.
   const size_t num_keys = 5;
   std::vector<fc::mldsa87_private_key> sks;
   std::vector<pq_public_key_type> pq_keys;
   for( size_t i = 0; i < num_keys; ++i ) {
      auto sk = make_test_private_key( "g01-bench-" + std::to_string( i ) );
      auto pk = make_test_pq_key( sk );
      sks.push_back( sk );
      pq_keys.push_back( pk );
   }

   // Account with PQ-only multisig authority (threshold = majority).
   authority auth;
   auth.weight_threshold = num_keys / 2 + 1;
   for( const auto& pk : pq_keys )
      auth.pq_key_auths.value[ pk ] = 1;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "benchacct";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   const auto& aidx = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "benchacct" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   const auto& acnt = *acnt_itr;

   // Build a transfer signed by all PQ keys.
   transfer_operation xfer_op;
   xfer_op.from = acnt.id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( std::move( xfer_op ) );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   // Sign with every PQ key — each signature is a valid ML-DSA-87 signature
   // over the BSIP-147 per-key message.
   for( size_t i = 0; i < sks.size(); ++i )
      sign_pq_leg( xfer_trx, db.get_chain_id(), sks[i], pq_keys[i] );

   // Benchmark precompute_parallel: runs PQ signature pre-verification in
   // parallel, off the block-push critical path (GOV-21).
   precomputable_transaction ptx( xfer_trx );
   const auto start = fc::time_point::now();
   BOOST_CHECK_NO_THROW( db.precompute_parallel( ptx ).wait() );
   const auto end = fc::time_point::now();
   const fc::microseconds elapsed = end - start;

   // Report latency for monitoring; assert it completes within a sane bound.
   BOOST_TEST_MESSAGE( "GOV-21: PQ precompute latency for " << num_keys
                        << " ML-DSA-87 signatures: " << elapsed.count()
                        << " microseconds" );
   BOOST_CHECK( elapsed < fc::seconds( 30 ) );
}

//------------------------------------------------------------------------------
// GOV-21: block-level PQ signature byte budget enforcement
//------------------------------------------------------------------------------
BOOST_FIXTURE_TEST_CASE( gov21_block_level_pq_signature_byte_budget, database_fixture )
{
   generate_block();

   // Create a PQ-only account
   auto sk = make_test_private_key( "g21-budget-seed" );
   auto pq_key = make_test_pq_key( sk );

   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = "g21budget";
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   db.push_transaction( trx, database::skip_nothing );
   generate_block();

   // Activate PQ serialization and set a small byte budget (one ML-DSA-87 sig)
   db.modify( db.get_global_properties(), [this]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
      p.parameters.extensions.value.maximum_signature_data_size = 4660;
   });
   generate_block();

   // Find the account
   const auto& aidx = db.get_index_type< account_index >().indices().get< by_name >();
   auto acnt_itr = aidx.find( "g21budget" );
   BOOST_REQUIRE( acnt_itr != aidx.end() );
   const auto& acnt = *acnt_itr;

   // Fund the account for transfer fees
   fund( acnt, asset( 10000 ) );
   generate_block();

   // Build two PQ-signed transfers (each ~4660 bytes of signature data)
   // Total would be 2 * 4660 = 9320 > 4660 budget. Use different amounts
   // so they get different transaction IDs.
   for( int i = 0; i < 2; ++i )
   {
      transfer_operation xfer_op;
      xfer_op.from = acnt.id;
      xfer_op.to = account_id_type();
      xfer_op.amount = asset( 1000 * (i + 1) ); // 1000 then 2000
      xfer_op.memo = fc::optional<memo_data>();

      signed_transaction xfer_trx;
      xfer_trx.operations.push_back( xfer_op );
      xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
      xfer_trx.validate();

      sign_pq_leg( xfer_trx, db.get_chain_id(), sk, pq_key );

      // Push as pending transaction
      db.push_transaction( xfer_trx, database::skip_nothing );
   }

   // Generate a block containing both transactions — should fail due to
   // PQ signature byte budget (2 * 4660 bytes > 4660 byte budget)
   BOOST_CHECK_THROW( generate_block(), fc::exception );
}
