/*
 * Copyright (c) 2018 Abit More, and contributors.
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

#include <graphene/app/api.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>

#include <fc/crypto/digest.hpp>
#include <fc/thread/thread.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

BOOST_FIXTURE_TEST_SUITE(network_broadcast_api_tests, database_fixture)

BOOST_AUTO_TEST_CASE( broadcast_transaction_with_callback_test ) {
   try {

      uint32_t called = 0;
      transaction_id_type seen_id;
      auto callback = [&]( const variant& v )
      {
         ++called;
         idump((v));
         auto callback_obj = v.as<graphene::app::network_broadcast_api::transaction_confirmation>(200);
         seen_id = callback_obj.id;
         BOOST_CHECK_EQUAL( callback_obj.trx.operations.size(), callback_obj.trx.operation_results.size() );
      };

      fc::ecc::private_key cid_key = fc::ecc::private_key::regenerate( fc::digest("key") );
      const account_id_type cid_id = create_account( "cid", cid_key.get_public_key() ).get_id();
      fund( cid_id(db) );

      auto nb_api = std::make_shared< graphene::app::network_broadcast_api >( app );

      set_expiration( db, trx );
      transfer_operation trans;
      trans.from = cid_id;
      trans.to   = account_id_type();
      trans.amount = asset(1);
      trx.operations.push_back( trans );
      sign( trx, cid_key );

      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );
      nb_api->broadcast_transaction_with_callback( callback, trx );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 1u );

      const auto broadcast_id = trx.id();
      trx.clear();

      generate_block();

      fc::usleep(fc::milliseconds(200)); // sleep a while to execute callback in another thread

      BOOST_CHECK_EQUAL( called, 1u );
      BOOST_CHECK( seen_id == broadcast_id );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );

      // A later block must not deliver the same confirmation again.
      generate_block();
      fc::usleep(fc::milliseconds(50));
      BOOST_CHECK_EQUAL( called, 1u );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE( broadcast_transaction_synchronous_test ) {
   try {
      fc::ecc::private_key cid_key = fc::ecc::private_key::regenerate( fc::digest("key") );
      const account_id_type cid_id = create_account( "cid", cid_key.get_public_key() ).get_id();
      fund( cid_id(db) );

      auto nb_api = std::make_shared< graphene::app::network_broadcast_api >( app );

      set_expiration( db, trx );
      transfer_operation trans;
      trans.from = cid_id;
      trans.to   = account_id_type();
      trans.amount = asset(1);
      trx.operations.push_back( trans );
      sign( trx, cid_key );
      const auto broadcast_id = trx.id();

      auto done = fc::async( [&]() {
         return nb_api->broadcast_transaction_synchronous( trx );
      } );

      const auto deadline = fc::time_point::now() + fc::seconds(5);
      while( nb_api->pending_callback_count() == 0 && fc::time_point::now() < deadline )
         fc::usleep( fc::milliseconds(10) );
      // Registration is visible before push_transaction() returns. Yield until that call is blocked
      // in wait(), so the transaction is in pending when the next block is produced.
      fc::usleep( fc::milliseconds(50) );
      BOOST_REQUIRE_EQUAL( nb_api->pending_callback_count(), 1u );

      generate_block();
      fc::usleep( fc::milliseconds(200) );

      BOOST_REQUIRE( done.ready() );
      BOOST_REQUIRE( !done.error() );
      const auto confirmation = done.wait()
            .as<graphene::app::network_broadcast_api::transaction_confirmation>( 200 );
      BOOST_CHECK( confirmation.id == broadcast_id );
      BOOST_CHECK_EQUAL( confirmation.trx.operations.size(), confirmation.trx.operation_results.size() );
      BOOST_CHECK_EQUAL( confirmation.trx.operations.size(), 1u );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE( broadcast_transaction_duplicate_callback_test ) {
   try {
      uint32_t called_first = 0;
      uint32_t called_second = 0;
      auto first = [&]( const variant& v )
      {
         ++called_first;
         v.as<graphene::app::network_broadcast_api::transaction_confirmation>( 200 );
      };
      auto second = [&]( const variant& v )
      {
         ++called_second;
         v.as<graphene::app::network_broadcast_api::transaction_confirmation>( 200 );
      };

      fc::ecc::private_key cid_key = fc::ecc::private_key::regenerate( fc::digest("key") );
      const account_id_type cid_id = create_account( "cid", cid_key.get_public_key() ).get_id();
      fund( cid_id(db) );

      auto nb_api = std::make_shared< graphene::app::network_broadcast_api >( app );

      set_expiration( db, trx );
      transfer_operation trans;
      trans.from = cid_id;
      trans.to   = account_id_type();
      trans.amount = asset(1);
      trx.operations.push_back( trans );
      sign( trx, cid_key );

      nb_api->broadcast_transaction_with_callback( first, trx );
      // Already accepted into pending. The second call throws, and both waiters stay registered.
      BOOST_CHECK_THROW( nb_api->broadcast_transaction_with_callback( second, trx ),
                         graphene::chain::duplicate_transaction );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 2u );

      generate_block();
      fc::usleep( fc::milliseconds(200) );

      BOOST_CHECK_EQUAL( called_first, 1u );
      BOOST_CHECK_EQUAL( called_second, 1u );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );

      generate_block();
      fc::usleep( fc::milliseconds(50) );
      BOOST_CHECK_EQUAL( called_first, 1u );
      BOOST_CHECK_EQUAL( called_second, 1u );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE( broadcast_transaction_expired_callback_test ) {
   try {
      uint32_t called = 0;
      auto callback = [&]( const variant& )
      {
         ++called;
      };

      fc::ecc::private_key cid_key = fc::ecc::private_key::regenerate( fc::digest("key") );
      const account_id_type cid_id = create_account( "cid", cid_key.get_public_key() ).get_id();
      fund( cid_id(db) );
      generate_block(); // commit the account before clear_pending() drops only the broadcast

      auto nb_api = std::make_shared< graphene::app::network_broadcast_api >( app );

      // Long enough that one block, including a maintenance skip, cannot pass it.
      const auto skip_slots = db.get_global_properties().parameters.maintenance_skip_slots;
      const auto lifetime = db.block_interval() * ( skip_slots + 2 );
      set_expiration( db, trx );
      trx.expiration = db.head_block_time() + lifetime;
      transfer_operation trans;
      trans.from = cid_id;
      trans.to   = account_id_type();
      trans.amount = asset(1);
      trx.operations.push_back( trans );
      sign( trx, cid_key );
      const auto expiration = trx.expiration;

      nb_api->broadcast_transaction_with_callback( callback, trx );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 1u );
      // Drop it from pending so block production does not include it before it expires.
      db.clear_pending();

      generate_block();
      fc::usleep( fc::milliseconds(50) );
      BOOST_CHECK( db.head_block_time() <= expiration );
      BOOST_CHECK_EQUAL( called, 0u );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 1u );

      for( int i = 0; i < 20 && db.head_block_time() <= expiration; ++i )
         generate_block();
      fc::usleep( fc::milliseconds(50) );
      BOOST_CHECK( db.head_block_time() > expiration );
      BOOST_CHECK_EQUAL( called, 0u );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );

      // A rejected push must not leave a waiter behind.
      trx.expiration = db.head_block_time() - fc::seconds(1);
      BOOST_CHECK_THROW( nb_api->broadcast_transaction_with_callback( callback, trx ), fc::exception );
      BOOST_CHECK_EQUAL( called, 0u );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );

      // Synchronous waiters are released with tx_expired instead of blocking forever.
      trx.clear();
      set_expiration( db, trx );
      trx.expiration = db.head_block_time() + lifetime;
      trx.operations.push_back( trans );
      sign( trx, cid_key );
      const auto sync_expiration = trx.expiration;

      auto done = fc::async( [&]() {
         return nb_api->broadcast_transaction_synchronous( trx );
      } );
      const auto deadline = fc::time_point::now() + fc::seconds(5);
      while( nb_api->pending_callback_count() == 0 && fc::time_point::now() < deadline )
         fc::usleep( fc::milliseconds(10) );
      // Let push_transaction() finish and the caller block in wait() before dropping pending.
      fc::usleep( fc::milliseconds(50) );
      BOOST_REQUIRE_EQUAL( nb_api->pending_callback_count(), 1u );

      db.clear_pending();
      for( int i = 0; i < 20 && db.head_block_time() <= sync_expiration; ++i )
         generate_block();
      fc::usleep( fc::milliseconds(200) );

      BOOST_REQUIRE( db.head_block_time() > sync_expiration );
      BOOST_REQUIRE( done.ready() );
      BOOST_CHECK_THROW( done.wait(), graphene::app::tx_expired );
      BOOST_CHECK_EQUAL( nb_api->pending_callback_count(), 0u );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE( broadcast_transaction_disabled_p2p_test ) {
   try {

      uint32_t called = 0;
      auto callback = [&]( const variant& v )
      {
         ++called;
      };

      fc::ecc::private_key cid_key = fc::ecc::private_key::regenerate( fc::digest("key") );
      const account_id_type cid_id = create_account( "cid", cid_key.get_public_key() ).get_id();
      fund( cid_id(db) );

      auto nb_api = std::make_shared< graphene::app::network_broadcast_api >( app );

      set_expiration( db, trx );
      transfer_operation trans;
      trans.from = cid_id;
      trans.to   = account_id_type();
      trans.amount = asset(1);
      trx.operations.push_back( trans );
      sign( trx, cid_key );

      BOOST_CHECK_THROW( nb_api->broadcast_transaction( trx ), fc::exception );
      BOOST_CHECK_THROW( nb_api->broadcast_transaction_with_callback( callback, trx ), fc::exception );
      BOOST_CHECK_EQUAL( called, 0u );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_CASE( broadcast_transaction_too_large ) {
   try {

      fc::ecc::private_key cid_key = fc::ecc::private_key::regenerate( fc::digest("key") );
      const account_id_type cid_id = create_account( "cid", cid_key.get_public_key() ).get_id();
      fund( cid_id(db) );

      auto nb_api = std::make_shared< graphene::app::network_broadcast_api >( app );

      generate_blocks( HARDFORK_CORE_1573_TIME + 10 );

      set_expiration( db, trx );
      transfer_operation trans;
      trans.from = cid_id;
      trans.to   = account_id_type();
      trans.amount = asset(1);
      for(int i = 0; i < 250; ++i )
         trx.operations.push_back( trans );
      sign( trx, cid_key );

      BOOST_CHECK_THROW( nb_api->broadcast_transaction( trx ), fc::exception );

   } FC_LOG_AND_RETHROW()
}

BOOST_AUTO_TEST_SUITE_END()
