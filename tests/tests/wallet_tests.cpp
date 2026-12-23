/*
 * Copyright (c) 2017 Cryptonomex, Inc., and contributors.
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

#include <array>
#include <cstring>
#include <memory>

#include <graphene/app/api.hpp>
#include <graphene/custom_operations/custom_operations_plugin.hpp>
#include <graphene/wallet/wallet.hpp>

#include <fc/crypto/base58.hpp>
#include <fc/crypto/hex.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/pq_types.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/io/fstream.hpp>
#include <fc/io/json.hpp>

// Private wallet implementation: the R14-04 tests inspect the sealed key maps.
#include "../../libraries/wallet/wallet_api_impl.hpp"

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;
using namespace graphene::wallet;

BOOST_FIXTURE_TEST_SUITE(wallet_tests, database_fixture)

namespace {

const std::string WALLET_TEST_PASSWORD = "correct horse battery staple 42";

/** Build a wallet_api wired to the fixture's in-process application. */
std::unique_ptr<wallet_api> make_test_wallet( database_fixture& fx, const std::string& filename )
{
   // The wallet constructor probes login_api::custom_operations(). When that
   // plugin is not registered, application::get_plugin() inserts a null entry
   // into its active-plugin map and application shutdown dereferences it.
   // Register the plugin (post-startup, so it is never initialized or used)
   // so the probe sees a real plugin object.
   if( !fx.app.is_plugin_enabled( "custom_operations" ) )
      fx.app.register_plugin<graphene::custom_operations::custom_operations_plugin>( true );

   auto login = std::make_shared<graphene::app::login_api>( fx.app );
   login->login( "", "" );
   fc::api<graphene::app::login_api> rapi( login );

   wallet_data initial;
   initial.chain_id = fx.db.get_chain_id();

   auto wallet = std::make_unique<wallet_api>( initial, rapi );
   wallet->set_wallet_filename( filename );
   return wallet;
}

std::array<unsigned char, 32> seed_from_label( const std::string& label )
{
   fc::sha256 h = fc::sha256::hash( label );
   std::array<unsigned char, 32> seed{};
   std::memcpy( seed.data(), h.data(), seed.size() );
   return seed;
}

std::string pq_wif_from_seed( const std::array<unsigned char, 32>& seed )
{
   return std::string( fc::PQ_WIF_PREFIX )
          + fc::to_base58( reinterpret_cast<const char*>( seed.data() ), seed.size() );
}

/** I1: per_key_message = SHA-256( pq_leg_digest || key_id ). */
fc::sha256 per_key_message( const signed_transaction& tx, const chain_id_type& chain_id,
                            const pq_public_key_type& key )
{
   fc::sha256 pq_leg_digest = tx.pq_leg_digest( chain_id );
   fc::sha256::encoder enc;
   fc::raw::pack( enc, pq_leg_digest );
   fc::raw::pack( enc, key.key_id() );
   return enc.result();
}

/** Register an account whose active and owner authorities are PQ-only. */
void register_pq_account( database_fixture& fx, const std::string& name, const pq_public_key_type& pq_key )
{
   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = name;
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = fx.db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   fx.db.push_transaction( trx, database::skip_nothing );
   fx.generate_block();
}

} // anonymous namespace

/***
 * Check the basic behavior of deriving potential owner keys from a brain key
 */
BOOST_AUTO_TEST_CASE(derive_owner_keys_from_brain_key) {
    try {
        /***
         * Act
         */
        unsigned int nbr_keys_desired = 3;
        vector<brain_key_info> derived_keys = graphene::wallet::utility::derive_owner_keys_from_brain_key("SOME WORDS GO HERE", nbr_keys_desired);


        /***
         * Assert: Check the number of derived keys
         */
        BOOST_CHECK_EQUAL(nbr_keys_desired, derived_keys.size());

        /***
         * Assert: Check that each derived key is unique
         */
        set<string> set_derived_public_keys;
        for (auto info : derived_keys) {
            string description = (string) info.pub_key;
            set_derived_public_keys.emplace(description);
        }
        BOOST_CHECK_EQUAL(nbr_keys_desired, set_derived_public_keys.size());

        /***
         * Assert: Check whether every public key begins with the expected prefix
         */
        string expected_prefix = GRAPHENE_ADDRESS_PREFIX;
        for (auto info : derived_keys) {
            string description = (string) info.pub_key;
            BOOST_CHECK_EQUAL(0u, description.find(expected_prefix));
        }

    } FC_LOG_AND_RETHROW()
}

/**
 * R14-04: PQ key material is sealed inside the password-encrypted blob, the
 * lock/unlock round trip preserves it, and nothing PQ-private lands on disk.
 */
BOOST_AUTO_TEST_CASE( wallet_seals_pq_keys_inside_blob )
{ try {
   const std::string filename = ( data_dir.path() / "wallet_g02_seal.wallet" ).string();

   auto wallet = make_test_wallet( *this, filename );
   wallet->set_password( WALLET_TEST_PASSWORD );
   wallet->unlock( WALLET_TEST_PASSWORD );

   const std::array<unsigned char, 32> pq_seed = seed_from_label( "g02-wallet-pq-signing" );
   const std::string pq_signing_wif = pq_wif_from_seed( pq_seed );
   BOOST_REQUIRE( wallet->import_pq_key( "", pq_signing_wif ) );

   const auto memo_keypair = fc::mlkem1024_keypair();
   const std::string dk_hex = fc::to_hex( memo_keypair.second.data() );
   BOOST_REQUIRE( wallet->import_pq_memo_key( "", dk_hex ) );

   wallet->save_wallet_file();

   std::string on_disk;
   fc::read_file_contents( filename, on_disk );
   BOOST_REQUIRE( !on_disk.empty() );
   BOOST_CHECK( on_disk.find( "cipher_keys" ) != std::string::npos );

   // No PQ private key material may be serialized outside the sealed blob.
   BOOST_CHECK_EQUAL( on_disk.find( pq_signing_wif ), std::string::npos );
   BOOST_CHECK_EQUAL( on_disk.find( fc::to_base58(
      reinterpret_cast<const char*>( pq_seed.data() ), pq_seed.size() ) ), std::string::npos );
   BOOST_CHECK_EQUAL( on_disk.find( dk_hex ), std::string::npos );
   BOOST_CHECK_EQUAL( on_disk.find( "pq_private_keys" ), std::string::npos );
   BOOST_CHECK_EQUAL( on_disk.find( "pq_memo_keys" ), std::string::npos );

   // The reloaded wallet file carries the sealed blob and no PQ maps.
   wallet_data reloaded = fc::json::from_file( filename )
                              .as<wallet_data>( 2 * GRAPHENE_MAX_NESTED_OBJECTS );
   BOOST_CHECK( !reloaded.cipher_keys.empty() );
   BOOST_CHECK( reloaded.pq_private_keys.empty() );
   BOOST_CHECK( reloaded.pq_memo_keys.empty() );

   // Lock wipes every PQ map from memory ...
   wallet->lock();
   BOOST_CHECK( wallet->is_locked() );
   BOOST_CHECK( wallet->my->_pq_keys.empty() );
   BOOST_CHECK( wallet->my->_pq_memo_keys.empty() );

   // ... and unlock restores them from the sealed blob.
   wallet->unlock( WALLET_TEST_PASSWORD );
   BOOST_CHECK( !wallet->is_locked() );

   fc::mldsa87_private_key pq_sk = fc::mldsa87_private_key::from_seed( pq_seed );
   const pq_public_key_type expected_pq_key( 0, pq_sk.public_key().data() );
   const pq_kem_key_type expected_memo_key( memo_keypair.first.data() );

   BOOST_REQUIRE_EQUAL( wallet->my->_pq_keys.size(), 1u );
   BOOST_CHECK( wallet->my->_pq_keys.count( expected_pq_key ) == 1 );
   BOOST_REQUIRE_EQUAL( wallet->my->_pq_memo_keys.size(), 1u );
   BOOST_CHECK( wallet->my->_pq_memo_keys.count( expected_memo_key ) == 1 );
   BOOST_CHECK_EQUAL( wallet->my->_pq_memo_keys.at( expected_memo_key ), dk_hex );

} FC_LOG_AND_RETHROW() }

/**
 * R14-04: a wrong password cannot open the sealed blob, and the wallet stays
 * locked until the right one arrives.
 */
BOOST_AUTO_TEST_CASE( wallet_rejects_wrong_password )
{ try {
   const std::string filename = ( data_dir.path() / "wallet_g02_wrong_pw.wallet" ).string();

   auto wallet = make_test_wallet( *this, filename );
   wallet->set_password( WALLET_TEST_PASSWORD );   // seals the blob, then locks
   wallet->save_wallet_file();
   BOOST_REQUIRE( wallet->is_locked() );

   BOOST_CHECK_THROW( wallet->unlock( "not the right password 42" ), fc::exception );
   BOOST_CHECK( wallet->is_locked() );

   wallet->unlock( WALLET_TEST_PASSWORD );
   BOOST_CHECK( !wallet->is_locked() );


} FC_LOG_AND_RETHROW() }

/**
 * R14-02 (wallet side / I1): the wallet signs SHA-256(pq_leg_digest || key_id),
 * the exact message check_authority() verifies, not the bare pq_leg_digest.
 */
BOOST_AUTO_TEST_CASE( wallet_signs_per_key_pq_message )
{ try {
   const std::array<unsigned char, 32> pq_seed = seed_from_label( "g02-wallet-sign" );
   fc::mldsa87_private_key pq_sk = fc::mldsa87_private_key::from_seed( pq_seed );
   pq_public_key_type pq_key( 0, pq_sk.public_key().data() );

   register_pq_account( *this, "pqwalletsign", pq_key );
   const account_object& acnt = get_account( "pqwalletsign" );
   transfer( account_id_type(), acnt.get_id(), asset( 1000000 ) );

   auto wallet = make_test_wallet( *this, ( data_dir.path() / "wallet_g02_sign.wallet" ).string() );
   wallet->set_password( WALLET_TEST_PASSWORD );
   wallet->unlock( WALLET_TEST_PASSWORD );
   BOOST_REQUIRE( wallet->import_pq_key( "pqwalletsign", pq_wif_from_seed( pq_seed ) ) );

   transfer_operation xfer_op;
   xfer_op.from = acnt.get_id();
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer;
   xfer.operations.push_back( xfer_op );
   db.current_fee_schedule().set_fee( xfer.operations.back() );
   xfer.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer.validate();

   signed_transaction signed_xfer = wallet->sign_transaction( xfer, false );

   BOOST_REQUIRE_EQUAL( signed_xfer.pq_signatures.value.size(), 1u );
   const pq_signature_type& pq_sig = signed_xfer.pq_signatures.value[0];
   BOOST_CHECK( pq_sig.key_ref() == pq_key.key_id() );

   // I1: the signature verifies over the per-key message ...
   fc::sha256 msg = per_key_message( signed_xfer, db.get_chain_id(), pq_key );
   std::vector<char> msg_bytes( msg.data(), msg.data() + 32 );
   BOOST_CHECK( fc::pq_single_verify( pq_sk.public_key(), msg_bytes, pq_sig.sig() ) );

   // ... and not over the bare pq_leg_digest (the pre-repair wallet message).
   fc::sha256 base_digest = signed_xfer.pq_leg_digest( db.get_chain_id() );
   std::vector<char> old_msg( base_digest.data(), base_digest.data() + 32 );
   BOOST_CHECK( !fc::pq_single_verify( pq_sk.public_key(), old_msg, pq_sig.sig() ) );

} FC_LOG_AND_RETHROW() }

/**
 * R14-02 cross-group acceptance (G01 owns verify_authority): a transaction
 * signed by the wallet's production signing path is accepted by the chain.
 */
BOOST_AUTO_TEST_CASE( wallet_pq_signature_authorizes_transaction )
{ try {
   const std::array<unsigned char, 32> pq_seed = seed_from_label( "g02-wallet-sign" );
   fc::mldsa87_private_key pq_sk = fc::mldsa87_private_key::from_seed( pq_seed );
   pq_public_key_type pq_key( 0, pq_sk.public_key().data() );

   register_pq_account( *this, "pqwalletauth", pq_key );
   const account_object& acnt = get_account( "pqwalletauth" );
   transfer( account_id_type(), acnt.get_id(), asset( 1000000 ) );

   auto wallet = make_test_wallet( *this, ( data_dir.path() / "wallet_g02_auth.wallet" ).string() );
   wallet->set_password( WALLET_TEST_PASSWORD );
   wallet->unlock( WALLET_TEST_PASSWORD );
   BOOST_REQUIRE( wallet->import_pq_key( "pqwalletauth", pq_wif_from_seed( pq_seed ) ) );

   transfer_operation xfer_op;
   xfer_op.from = acnt.get_id();
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer;
   xfer.operations.push_back( xfer_op );
   db.current_fee_schedule().set_fee( xfer.operations.back() );
   xfer.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer.validate();

   signed_transaction signed_xfer = wallet->sign_transaction( xfer, false );
   BOOST_REQUIRE_EQUAL( signed_xfer.pq_signatures.value.size(), 1u );

   // The chain's authority check must accept the wallet-produced signature.
   db.push_transaction( signed_xfer, database::skip_nothing );

} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
