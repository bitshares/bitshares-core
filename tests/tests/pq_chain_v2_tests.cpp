/*
 * Copyright (c) 2026 BitShares contributors.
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

// v2 transactions in the chain (BSIP PQ-A sections 4, 5 and 7): hardfork gate, block
// sidecar, pop / re-apply, chain limits and the signature fee.

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/protocol/transaction_v2.hpp>
#include <graphene/app/database_api.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   struct pq_chain_fixture : database_fixture
   {
      const fc::pq::private_key lattice_key =
            fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_65, fc::sha256::hash( std::string( "chain-l" ) ) );
      const fc::pq::private_key hash_key =
            fc::pq::private_key::from_seed( fc::pq::scheme::slh_dsa_sha2_128f, fc::sha256::hash( std::string( "chain-h" ) ) );

      /// Gives @p acct dual-family owner and active authorities (ML-DSA-65 and SLH-DSA-SHA2-128f,
      /// 2-of-2), then generates a block so that no setup transaction stays pending.
      void make_dual_family( const account_object& acct, const fc::ecc::private_key& current_key )
      {
         account_update_operation op;
         op.account = acct.id;
         op.active = authority( 2, pq_commitment_key( lattice_key.get_public_key() ), 1,
                                   pq_commitment_key( hash_key.get_public_key() ), 1 );
         op.owner = op.active;
         signed_transaction trx;
         trx.operations.push_back( op );
         set_expiration( db, trx );
         sign( trx, current_key );
         PUSH_TX( db, trx );
         generate_block();
      }

      signed_transaction_v2 transfer_v2( account_id_type from, account_id_type to, int64_t amount, int64_t fee = 0 )
      {
         transfer_operation op;
         op.from = from;
         op.to = to;
         op.amount = asset( amount );
         op.fee = asset( fee );
         signed_transaction_v2 trx;
         trx.operations.push_back( op );
         set_expiration( db, trx );
         return trx;
      }

      /// Signed v1 transfer (the fixture's transfer() helper does not sign)
      void signed_transfer( account_id_type from, const fc::ecc::private_key& key, account_id_type to, int64_t amount )
      {
         // built in place: copying a transfer_operation here makes GCC warn about the empty memo
         signed_transaction trx;
         trx.operations.emplace_back( transfer_operation() );
         auto& op = trx.operations.back().get<transfer_operation>();
         op.from = from;
         op.to = to;
         op.amount = asset( amount );
         set_expiration( db, trx );
         sign( trx, key );
         PUSH_TX( db, trx );
      }

      void sign_dual( signed_transaction_v2& trx )
      {
         trx.sign( lattice_key, db.get_chain_id() );
         trx.sign( hash_key, db.get_chain_id() );
      }

      void set_pq_options( const pq_chain_options& o )
      {
         db.modify( db.get_global_properties(), [&o]( global_property_object& gpo ) {
            gpo.parameters.extensions.value.pq_options = o;
         } );
      }
   };

} // anonymous namespace

BOOST_FIXTURE_TEST_SUITE( pq_chain_v2_tests, pq_chain_fixture )

BOOST_AUTO_TEST_CASE( v2_rejected_before_hardfork )
{ try {
   ACTORS( (alice)(bob) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   make_dual_family( alice, alice_private_key );

   auto trx = transfer_v2( alice_id, bob_id, 1000 );
   sign_dual( trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx.to_signed_transaction() ), fc::exception );

   // a block that carries v2 signatures before the hardfork is rejected
   signed_transaction v1;
   transfer_operation op;
   op.from = committee_account;
   op.to = bob_id;
   op.amount = asset( 1 );
   v1.operations.push_back( op );
   set_expiration( db, v1 );
   PUSH_TX( db, v1, ~0 );
   signed_block b = generate_block();
   BOOST_REQUIRE_EQUAL( b.transactions.size(), 1u );
   db.pop_block();
   db.clear_pending();
   b.transactions[0].signatures.clear();
   b.extensions.value.v2_signatures = vector<trx_v2_signatures>{ trx_v2_signatures{ 0, trx.signatures } };
   BOOST_CHECK_THROW( PUSH_BLOCK( db, b, database::skip_witness_signature | database::skip_merkle_check ),
                      fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( v2_transfer_after_hardfork )
{ try {
   ACTORS( (alice)(bob) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   make_dual_family( alice, alice_private_key );

   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();

   // the old ECDSA key no longer works for alice
   {
      signed_transaction t;
      transfer_operation op;
      op.from = alice_id;
      op.to = bob_id;
      op.amount = asset( 1 );
      t.operations.push_back( op );
      set_expiration( db, t );
      sign( t, alice_private_key );
      BOOST_CHECK_THROW( PUSH_TX( db, t ), fc::exception );
   }

   // one family alone does not satisfy the dual-family authority
   {
      auto t = transfer_v2( alice_id, bob_id, 1000 );
      t.sign( lattice_key, db.get_chain_id() );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }

   // v1 signatures next to v2 signatures are rejected
   {
      auto t = transfer_v2( alice_id, bob_id, 1000 );
      sign_dual( t );
      auto st = t.to_signed_transaction();
      st.sign( alice_private_key, db.get_chain_id() );
      BOOST_CHECK_THROW( PUSH_TX( db, st ), fc::exception );
   }

   auto trx = transfer_v2( alice_id, bob_id, 1000 );
   sign_dual( trx );
   PUSH_TX( db, trx.to_signed_transaction() );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 1000 );

   signed_block b = generate_block();
   BOOST_REQUIRE_EQUAL( b.transactions.size(), 1u );
   BOOST_REQUIRE( b.has_v2_signatures() );
   BOOST_CHECK_EQUAL( b.extensions.value.v2_signatures->size(), 1u );
   BOOST_CHECK_EQUAL( b.extensions.value.v2_signatures->front().trx_in_block, 0u );
   BOOST_CHECK( b.transactions[0].signatures.empty() );
   BOOST_CHECK( b.transactions[0].id() == trx.id() );

   // the stored block carries the sidecar
   auto stored = db.fetch_block_by_number( b.block_num() );
   BOOST_REQUIRE( stored.valid() );
   BOOST_CHECK( stored->has_v2_signatures() );
   BOOST_CHECK( stored->id() == b.id() );

   // pop the block: the transaction goes back to pending with its v2 signatures (popped
   // transactions are re-applied when the next block is pushed, so it lands one block later)
   db.pop_block();
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 0 );
   // (db.generate_block directly: the fixture's generate_block() clears pending transactions)
   signed_block empty = db.generate_block( db.get_slot_time( 1 ), db.get_scheduled_witness( 1 ),
                                           init_account_priv_key, ~0 );
   BOOST_CHECK( empty.transactions.empty() );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 1000 );   // pending again
   signed_block b2 = generate_block();
   BOOST_REQUIRE_EQUAL( b2.transactions.size(), 1u );
   BOOST_CHECK( b2.has_v2_signatures() );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 1000 );

   // a block received from the network (serialized, no in-memory v2 signatures) validates
   // with full checks except the witness signature (the fixture does not sign blocks)
   const uint32_t skip = database::skip_witness_signature;
   db.pop_block();
   db.clear_pending();
   const auto wire = fc::raw::pack( b2 );
   const auto received = fc::raw::unpack<signed_block>( wire );
   BOOST_CHECK( received.transactions[0].v2_signatures.empty() );
   PUSH_BLOCK( db, received, skip );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 1000 );

   // the same block with a broken sidecar is rejected
   db.pop_block();
   db.clear_pending();
   // modified copies go through serialization so that no cached id or signee is carried over
   auto fresh = []( const signed_block& blk ) { return fc::raw::unpack<signed_block>( fc::raw::pack( blk ) ); };
   {
      auto bad = received;
      bad.extensions.value.v2_signatures->front().trx_in_block = 1;   // no such transaction
      BOOST_CHECK_THROW( PUSH_BLOCK( db, fresh( bad ), skip ), fc::exception );
   }
   {
      auto bad = received;
      bad.extensions.value.v2_signatures->front().signatures.pop_back();   // hash-based signature removed
      BOOST_CHECK_THROW( PUSH_BLOCK( db, fresh( bad ), skip ), fc::exception );
   }
   {
      auto bad = received;
      bad.extensions.value.v2_signatures.reset();   // signatures stripped
      BOOST_CHECK_THROW( PUSH_BLOCK( db, fresh( bad ), skip ), fc::exception );
   }
   // the block id covers the sidecar
   {
      auto changed = received;
      changed.extensions.value.v2_signatures->front().signatures.pop_back();
      BOOST_CHECK( fresh( changed ).id() != fresh( received ).id() );
   }
   // parallel pre-computation (blocks from the network, replay) verifies the v2 signatures of the
   // header in the transaction workers and caches the keys on the transactions
   {
      const auto pre = fresh( received );
      db.precompute_parallel( pre, skip ).wait();
      const flat_set<public_key_type> expected{ pq_commitment_key( lattice_key.get_public_key() ),
                                                pq_commitment_key( hash_key.get_public_key() ) };
      BOOST_CHECK( pre.transactions[0].get_signature_keys( db.get_chain_id() ) == expected );
      PUSH_BLOCK( db, pre, skip );
      BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 1000 );
      db.pop_block();
      db.clear_pending();
   }
   {
      // valid signatures of another transaction: rejected already by the pre-computation
      auto other = transfer_v2( alice_id, bob_id, 999 );
      sign_dual( other );
      auto bad = received;
      bad.extensions.value.v2_signatures->front().signatures = other.signatures;
      const auto bad_block = fresh( bad );
      BOOST_CHECK_THROW( db.precompute_parallel( bad_block, skip ).wait(), fc::exception );
      BOOST_CHECK_THROW( PUSH_BLOCK( db, fresh( bad ), skip ), fc::exception );
   }
   PUSH_BLOCK( db, received, skip );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 1000 );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( v2_limits_and_fees )
{ try {
   ACTORS( (alice)(bob) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   make_dual_family( alice, alice_private_key );
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();

   const share_type transfer_fee = db.current_fee_schedule().calculate_fee( transfer_operation() ).amount;

   pq_chain_options o;
   o.signature_fees.default_fee = 300;
   o.signature_fees.fee_per_signature[ static_cast<uint8_t>( fc::pq::scheme::slh_dsa_sha2_128f ) ] = 700;
   set_pq_options( o );

   // the signature fee (300 + 700) is added to the first operation's fee
   {
      auto t = transfer_v2( alice_id, bob_id, 10, transfer_fee.value + 999 );
      sign_dual( t );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }
   {
      auto t = transfer_v2( alice_id, bob_id, 11, transfer_fee.value + 1000 );
      sign_dual( t );
      const auto before = get_balance( alice_id, asset_id_type() );
      PUSH_TX( db, t.to_signed_transaction() );
      BOOST_CHECK_EQUAL( before - get_balance( alice_id, asset_id_type() ), 11 + transfer_fee.value + 1000 );
   }

   // count limit
   o.max_pq_signatures_per_trx = 1;
   set_pq_options( o );
   {
      auto t = transfer_v2( alice_id, bob_id, 12, transfer_fee.value + 1000 );
      sign_dual( t );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }
   o.max_pq_signatures_per_trx = 16;

   // size limit
   o.maximum_transaction_signature_size = 5000;   // below one SLH-DSA-SHA2-128f signature
   set_pq_options( o );
   {
      auto t = transfer_v2( alice_id, bob_id, 13, transfer_fee.value + 1000 );
      sign_dual( t );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }
   o.maximum_transaction_signature_size = 65536;

   // a disabled scheme makes the transaction invalid
   o.disabled_pq_schemes = { static_cast<uint8_t>( fc::pq::scheme::ml_dsa_65 ) };
   set_pq_options( o );
   {
      auto t = transfer_v2( alice_id, bob_id, 14, transfer_fee.value + 1000 );
      sign_dual( t );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
   }
   o.disabled_pq_schemes.clear();
   set_pq_options( o );
   {
      auto t = transfer_v2( alice_id, bob_id, 15, transfer_fee.value + 1000 );
      sign_dual( t );
      PUSH_TX( db, t.to_signed_transaction() );
   }
   generate_block();
} FC_LOG_AND_RETHROW() }

// BSIP PQ-A section 7: get_required_fees with the expected signature schemes
BOOST_AUTO_TEST_CASE( required_fees_with_signature_schemes )
{ try {
   ACTORS( (alice)(bob) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   make_dual_family( alice, alice_private_key );
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();

   graphene::app::database_api db_api( db );
   const vector<fc::pq::scheme> dual = { fc::pq::scheme::ml_dsa_65, fc::pq::scheme::slh_dsa_sha2_128f };
   const share_type transfer_fee = db.current_fee_schedule().calculate_fee( transfer_operation() ).amount;
   auto fee_of = []( const fc::variant& v ) { return v.as<asset>( GRAPHENE_MAX_NESTED_OBJECTS ); };

   transfer_operation t1;
   t1.from = alice_id;
   t1.to = bob_id;
   t1.amount = asset( 10 );
   const vector<operation> two_transfers = { t1, t1 };

   // without pq_options there is no signature fee
   {
      const auto plain = db_api.get_required_fees( two_transfers, "1.3.0" );
      const auto with  = db_api.get_required_fees( two_transfers, "1.3.0", dual );
      BOOST_CHECK( fee_of( plain[0] ) == asset( transfer_fee ) );
      BOOST_CHECK( fee_of( with[0] ) == asset( transfer_fee ) );
   }

   pq_chain_options o;
   o.signature_fees.default_fee = 300;
   o.signature_fees.fee_per_signature[ static_cast<uint8_t>( fc::pq::scheme::slh_dsa_sha2_128f ) ] = 700;
   set_pq_options( o );

   // the fee goes on the first operation only; omitted or empty list: unchanged
   {
      const auto plain = db_api.get_required_fees( two_transfers, "1.3.0" );
      const auto empty = db_api.get_required_fees( two_transfers, "1.3.0", vector<fc::pq::scheme>() );
      const auto with  = db_api.get_required_fees( two_transfers, "1.3.0", dual );
      BOOST_CHECK( fee_of( plain[0] ) == asset( transfer_fee ) );
      BOOST_CHECK( fee_of( empty[0] ) == asset( transfer_fee ) );
      BOOST_CHECK( fee_of( with[0] ) == asset( transfer_fee + 1000 ) );
      BOOST_CHECK( fee_of( with[1] ) == asset( transfer_fee ) );
   }

   // the fee computed by the API is exactly enough for the chain
   {
      const auto with = db_api.get_required_fees( { t1 }, "1.3.0", dual );
      auto t = transfer_v2( alice_id, bob_id, 10, fee_of( with[0] ).amount.value - 1 );
      sign_dual( t );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
      t = transfer_v2( alice_id, bob_id, 10, fee_of( with[0] ).amount.value );
      sign_dual( t );
      PUSH_TX( db, t.to_signed_transaction() );
   }

   // a proposal as first operation: the fee goes on the proposal, not on the proposed operations
   {
      proposal_create_operation pop;
      pop.fee_paying_account = alice_id;
      pop.expiration_time = db.head_block_time() + fc::days( 1 );
      pop.proposed_ops.emplace_back( t1 );
      const auto plain = db_api.get_required_fees( { pop }, "1.3.0" );
      const auto with  = db_api.get_required_fees( { pop }, "1.3.0", dual );
      const auto p = plain[0].as<std::pair<asset, fc::variants>>( GRAPHENE_MAX_NESTED_OBJECTS );
      const auto w = with[0].as<std::pair<asset, fc::variants>>( GRAPHENE_MAX_NESTED_OBJECTS );
      BOOST_CHECK( w.first == p.first + asset( 1000 ) );
      BOOST_REQUIRE_EQUAL( w.second.size(), 1u );
      BOOST_CHECK( fee_of( w.second[0] ) == fee_of( p.second[0] ) );
   }

   // paid in another asset: the signature fee is added before the conversion, as the chain does
   {
      const asset_object& uia = create_user_issued_asset( "FEEUIA", alice, 0,
                                                          price( asset( 3, asset_id_type( 1 ) ), asset( 7 ) ) );
      const asset_id_type uia_id = uia.get_id();
      issue_uia( alice, asset( 10000000, uia_id ) );
      fund_fee_pool( committee_account( db ), uia_id( db ), 100000 );
      generate_block();

      const auto with = db_api.get_required_fees( { t1 }, "FEEUIA", dual );
      const asset required = fee_of( with[0] );
      BOOST_CHECK( required.asset_id == uia_id );
      BOOST_CHECK( required == asset( transfer_fee + 1000 ).multiply_and_round_up( uia_id( db ).options.core_exchange_rate ) );

      auto t = transfer_v2( alice_id, bob_id, 10 );
      t.operations.front().get<transfer_operation>().fee = asset( required.amount - 1, uia_id );
      sign_dual( t );
      BOOST_CHECK_THROW( PUSH_TX( db, t.to_signed_transaction() ), fc::exception );
      t = transfer_v2( alice_id, bob_id, 10 );
      t.operations.front().get<transfer_operation>().fee = required;
      sign_dual( t );
      PUSH_TX( db, t.to_signed_transaction() );
   }

   // unknown schemes and too many signatures are refused
   BOOST_CHECK_THROW( db_api.get_required_fees( { t1 }, "1.3.0", vector<fc::pq::scheme>{ fc::pq::scheme::unknown } ),
                      fc::exception );
   o.max_pq_signatures_per_trx = 1;
   set_pq_options( o );
   BOOST_CHECK_THROW( db_api.get_required_fees( { t1 }, "1.3.0", dual ), fc::exception );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( v1_and_v2_in_one_block )
{ try {
   ACTORS( (alice)(bob)(carol) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer( committee_account, carol_id, asset( 1000000 ) );
   make_dual_family( alice, alice_private_key );
   generate_blocks( HARDFORK_PQ1_TIME );
   generate_block();

   // v1 from carol, v2 from alice, v1 from carol, v2 from carol with an ECDSA entry over the v2 digest
   signed_transfer( carol_id, carol_private_key, bob_id, 1 );
   auto a = transfer_v2( alice_id, bob_id, 2 );
   sign_dual( a );
   PUSH_TX( db, a.to_signed_transaction() );
   signed_transfer( carol_id, carol_private_key, bob_id, 3 );
   auto c = transfer_v2( carol_id, bob_id, 4 );
   c.sign( carol_private_key, db.get_chain_id() );
   PUSH_TX( db, c.to_signed_transaction() );

   signed_block b = generate_block();
   BOOST_REQUIRE_EQUAL( b.transactions.size(), 4u );
   BOOST_REQUIRE( b.has_v2_signatures() );
   const auto& sidecar = *b.extensions.value.v2_signatures;
   BOOST_REQUIRE_EQUAL( sidecar.size(), 2u );
   BOOST_CHECK_EQUAL( sidecar[0].trx_in_block, 1u );
   BOOST_CHECK_EQUAL( sidecar[1].trx_in_block, 3u );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 10 );

   // JSON round trip of the block keeps the sidecar
   const auto json = fc::json::to_string( b );
   const auto from_json = fc::json::from_string( json ).as<signed_block>( GRAPHENE_MAX_NESTED_OBJECTS );
   BOOST_CHECK( from_json.id() == b.id() );

   // re-apply from the wire with full checks
   db.pop_block();
   db.clear_pending();
   PUSH_BLOCK( db, fc::raw::unpack<signed_block>( fc::raw::pack( b ) ), database::skip_witness_signature );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), 10 );

   // a block without v2 transactions keeps the old JSON form of its extensions
   signed_block plain = generate_block();
   BOOST_CHECK( !plain.has_v2_signatures() );
   const auto v = fc::variant( plain, GRAPHENE_MAX_NESTED_OBJECTS );
   BOOST_CHECK( v.get_object()["extensions"].is_array() );
   BOOST_CHECK_EQUAL( v.get_object()["extensions"].size(), 0u );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
