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
// Memo v2 with the hybrid KEM (BSIP PQ-E sections 1 to 3).

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>
#include <fc/crypto/pq.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   const auto bob_memo = fc::pq::hybrid::private_key::derive( std::vector<char>( 32, 'b' ), "memo", 0, true );
   const auto bob_memo_mlkem_only =
         fc::pq::hybrid::private_key::derive( std::vector<char>( 32, 'b' ), "memo", 0, false );
   const auto alice_memo = fc::pq::hybrid::private_key::derive( std::vector<char>( 32, 'a' ), "memo", 0, true );

   struct pq_memo_fixture : database_fixture
   {
      void pass_pq1()
      {
         generate_blocks( HARDFORK_PQ1_TIME );
         generate_block();
      }

      processed_transaction push_unsigned( const operation& op )
      {
         signed_transaction t;
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         return PUSH_TX( db, t, ~0 );
      }

      void set_memo_key_now( account_id_type a, const fc::pq::hybrid::public_key& k )
      {
         db.modify( a( db ), [&k]( account_object& o ) { o.options.extensions.value.memo_pq_key = k; } );
      }

      transfer_operation memo_transfer( account_id_type from, account_id_type to, const memo_data_v2& memo )
      {
         transfer_operation op;
         op.from = from;
         op.to = to;
         op.amount = asset( 1000 );
         op.extensions.value.memo_v2 = memo;
         return op;
      }
   };

   template<typename T>
   void check_legacy_void_extension( const T& value )
   {
      // a former extensions_type holding one void_t entry ends with 01 00 instead of 00
      auto bytes = fc::raw::pack( value );
      BOOST_REQUIRE( !bytes.empty() && bytes.back() == 0 );
      bytes.back() = 1;
      bytes.push_back( 0 );
      const auto parsed = fc::raw::unpack<T>( bytes );
      BOOST_CHECK( parsed.extensions.value.null_ext.valid() );
      BOOST_CHECK( fc::raw::pack( parsed ) == bytes );   // ids and digests stay unchanged
   }
}

BOOST_FIXTURE_TEST_SUITE( pq_memo_tests, pq_memo_fixture )

BOOST_AUTO_TEST_CASE( serialization_compatibility )
{ try {
   transfer_operation t;
   t.from = account_id_type( 1 );
   t.to = account_id_type( 2 );
   t.amount = asset( 5 );
   check_legacy_void_extension( t );
   account_options o;
   check_legacy_void_extension( o );

   // empty extensions serialize as before (one zero byte)
   BOOST_CHECK_EQUAL( fc::raw::pack( t.extensions ).size(), 1u );
   BOOST_CHECK_EQUAL( fc::raw::pack( o.extensions ).size(), 1u );
   // "extensions": [] still parses
   auto v = fc::json::from_string( fc::json::to_string( t ) ).get_object();
   BOOST_CHECK( v["extensions"].is_array() || v["extensions"].is_object() );
   fc::mutable_variant_object mv( v );
   mv["extensions"] = fc::variants();
   BOOST_CHECK( !fc::variant( mv ).as<transfer_operation>( 20 ).extensions.value.memo_v2.valid() );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( memo_round_trip_and_validation )
{ try {
   const auto chain_id = db.get_chain_id();
   const auto memo = seal_memo_v2( chain_id, alice_memo.get_public_key(), bob_memo.get_public_key(), "hello bob" );
   BOOST_CHECK( memo.from == alice_memo.get_public_key().commitment() );
   BOOST_CHECK( memo.to == bob_memo.get_public_key().commitment() );
   BOOST_CHECK_NO_THROW( memo.validate() );
   BOOST_CHECK_EQUAL( open_memo_v2( chain_id, bob_memo, memo ), "hello bob" );
   BOOST_CHECK_THROW( open_memo_v2( chain_id, alice_memo, memo ), fc::exception );        // not for alice
   BOOST_CHECK_THROW( open_memo_v2( fc::sha256::hash( std::string( "other chain" ) ), bob_memo, memo ),
                      fc::exception );                                                     // AAD: chain id
   auto changed_from = memo;
   changed_from.from = fc::sha256();
   BOOST_CHECK_THROW( open_memo_v2( chain_id, bob_memo, changed_from ), fc::exception );   // AAD: sender
   auto changed_text = memo;
   changed_text.message.ciphertext[0] ^= 1;
   BOOST_CHECK_THROW( open_memo_v2( chain_id, bob_memo, changed_text ), fc::exception );

   // without a sender key, from is zero
   const auto anon = seal_memo_v2( chain_id, {}, bob_memo.get_public_key(), "x" );
   BOOST_CHECK( anon.from == fc::sha256() );
   BOOST_CHECK_EQUAL( open_memo_v2( chain_id, bob_memo, anon ), "x" );

   // binary and JSON round trip
   const auto bin = fc::raw::unpack<memo_data_v2>( fc::raw::pack( memo ) );
   BOOST_CHECK_EQUAL( open_memo_v2( chain_id, bob_memo, bin ), "hello bob" );
   const auto json = fc::json::from_string( fc::json::to_string( memo ) ).as<memo_data_v2>( 20 );
   BOOST_CHECK_EQUAL( open_memo_v2( chain_id, bob_memo, json ), "hello bob" );

   // stateless checks
   auto no_to = memo;
   no_to.to = fc::sha256();
   BOOST_CHECK_THROW( no_to.validate(), fc::exception );
   auto ecdh_only = memo;
   ecdh_only.message.kem_ciphertexts.pop_back();          // drop ML-KEM (highest id)
   BOOST_CHECK_THROW( ecdh_only.validate(), fc::exception );
   auto swapped = memo;
   std::swap( swapped.message.kem_ciphertexts[0], swapped.message.kem_ciphertexts[1] );
   BOOST_CHECK_THROW( swapped.validate(), fc::exception );

   transfer_operation t = memo_transfer( account_id_type( 1 ), account_id_type( 2 ), memo );
   t.fee = asset( 0 );
   BOOST_CHECK_NO_THROW( t.validate() );
   t.memo = memo_data();
   BOOST_CHECK_THROW( t.validate(), fc::exception );      // memo and memo_v2
   t.memo.reset();

   // the memo is charged per kB
   transfer_operation plain = t;
   plain.extensions.value.memo_v2.reset();
   transfer_operation::fee_params_t fp;
   BOOST_CHECK( t.calculate_fee( fp ) > plain.calculate_fee( fp ) );

   // memo_pq_key: JSON parsing applies the FIPS 203 check
   account_options o;
   o.extensions.value.memo_pq_key = bob_memo.get_public_key();
   const auto o2 = fc::json::from_string( fc::json::to_string( o ) ).as<account_options>( 20 );
   BOOST_CHECK( o2.extensions.value.memo_pq_key->commitment() == bob_memo.get_public_key().commitment() );
   BOOST_CHECK_NO_THROW( o.validate() );
   o.extensions.value.memo_pq_key->mlkem.assign( fc::pq::kem::public_key_size, char( 0xff ) );
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   BOOST_CHECK_THROW( fc::json::from_string( fc::json::to_string( o ) ).as<account_options>( 20 ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( memo_v2_on_chain )
{ try {
   ACTORS( (alice)(bob)(carol) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   const auto chain_id = db.get_chain_id();

   // before HF-PQ1: neither memo keys nor v2 memos
   account_update_operation up;
   up.account = bob_id;
   up.new_options = bob_id( db ).options;
   up.new_options->extensions.value.memo_pq_key = bob_memo.get_public_key();
   GRAPHENE_REQUIRE_THROW( push_unsigned( up ), fc::exception );
   generate_block();
   set_memo_key_now( bob_id, bob_memo.get_public_key() );
   const auto memo = seal_memo_v2( chain_id, {}, bob_memo.get_public_key(), "pq hello" );
   GRAPHENE_REQUIRE_THROW( push_unsigned( memo_transfer( alice_id, bob_id, memo ) ), fc::exception );
   generate_block();
   db.modify( bob_id( db ), []( account_object& o ) { o.options.extensions.value.memo_pq_key.reset(); } );

   pass_pq1();

   // setting the key is a delayed spending-power change (PQ-C section 2)
   push_unsigned( up );
   BOOST_CHECK( !bob_id( db ).options.extensions.value.memo_pq_key.valid() );
   const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
   BOOST_REQUIRE( idx.find( bob_id ) != idx.end() );
   generate_block();
   set_memo_key_now( bob_id, bob_memo.get_public_key() );
   generate_block();

   // a v2 memo to bob is accepted and readable with his key
   const auto trx = push_unsigned( memo_transfer( alice_id, bob_id, memo ) );
   const auto& on_chain = trx.operations[0].get<transfer_operation>().extensions.value.memo_v2;
   BOOST_REQUIRE( on_chain.valid() );
   BOOST_CHECK_EQUAL( open_memo_v2( chain_id, bob_memo, *on_chain ), "pq hello" );
   generate_block();

   // recipient without memo_pq_key
   GRAPHENE_REQUIRE_THROW( push_unsigned( memo_transfer( alice_id, carol_id, memo ) ), fc::exception );
   // encrypted to another key
   const auto to_alice = seal_memo_v2( chain_id, {}, alice_memo.get_public_key(), "x" );
   GRAPHENE_REQUIRE_THROW( push_unsigned( memo_transfer( alice_id, bob_id, to_alice ) ), fc::exception );
   // components must match bob's key: a memo without the ECDH part is a downgrade
   auto stripped = memo;
   stripped.message.kem_ciphertexts.erase( stripped.message.kem_ciphertexts.begin() );
   GRAPHENE_REQUIRE_THROW( push_unsigned( memo_transfer( alice_id, bob_id, stripped ) ), fc::exception );
   // ... and a key without ECDH gets memos without it
   generate_block();
   set_memo_key_now( bob_id, bob_memo_mlkem_only.get_public_key() );
   generate_block();
   const auto mlkem_only = seal_memo_v2( chain_id, {}, bob_memo_mlkem_only.get_public_key(), "ml-kem only" );
   BOOST_CHECK_EQUAL( mlkem_only.message.kem_ciphertexts.size(), 1u );
   push_unsigned( memo_transfer( alice_id, bob_id, mlkem_only ) );
   GRAPHENE_REQUIRE_THROW( push_unsigned( memo_transfer( alice_id, bob_id, memo ) ), fc::exception );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( memo_v2_on_other_operations )
{ try {
   generate_blocks( HARDFORK_CORE_1468_TIME );
   generate_block();
   set_expiration( db, trx );
   set_htlc_committee_parameters();
   set_expiration( db, trx );
   ACTORS( (alice)(bob) );
   const auto chain_id = db.get_chain_id();
   transfer( committee_account, alice_id, asset( 100000 * GRAPHENE_BLOCKCHAIN_PRECISION ) );
   transfer( committee_account, bob_id, asset( 100000 * GRAPHENE_BLOCKCHAIN_PRECISION ) );
   const auto& uia = create_user_issued_asset( "PQMEMO", alice_id( db ), override_authority );
   const auto uia_id = uia.get_id();
   issue_uia( bob_id, asset( 10000, uia_id ) );
   generate_block();
   set_memo_key_now( bob_id, bob_memo.get_public_key() );
   const auto memo = seal_memo_v2( chain_id, {}, bob_memo.get_public_key(), "pq" );
   const auto to_alice = seal_memo_v2( chain_id, {}, alice_memo.get_public_key(), "pq" );

   override_transfer_operation ot;
   ot.issuer = alice_id;
   ot.from = bob_id;
   ot.to = account_id_type( 0 );   // set below
   ot.amount = asset( 10, uia_id );
   asset_issue_operation issue;
   issue.issuer = alice_id;
   issue.asset_to_issue = asset( 10, uia_id );
   issue.issue_to_account = bob_id;
   issue.extensions.value.memo_v2 = memo;
   htlc_create_operation htlc;
   htlc.from = alice_id;
   htlc.to = bob_id;
   htlc.amount = asset( 10 );
   htlc.preimage_hash = fc::sha256::hash( std::string( "secret" ) );
   htlc.preimage_size = 6;
   htlc.claim_period_seconds = 3600;
   htlc.extensions.value.memo_v2 = memo;

   // validation: not together with a v1 memo
   auto both = issue;
   both.memo = memo_data();
   BOOST_CHECK_THROW( both.validate(), fc::exception );
   auto both_htlc = htlc;
   both_htlc.extensions.value.memo = memo_data();
   BOOST_CHECK_THROW( both_htlc.validate(), fc::exception );
   // the memo makes the operation more expensive
   asset_issue_operation plain = issue;
   plain.extensions.value.memo_v2.reset();
   asset_issue_operation::fee_params_t issue_fees;
   issue_fees.price_per_kbyte = 1000;
   BOOST_CHECK( issue.calculate_fee( issue_fees ) > plain.calculate_fee( issue_fees ) );

   // before HF-PQ1 a memo_v2 is rejected
   ot.from = bob_id;
   ot.to = alice_id;
   ot.extensions.value.memo_v2 = to_alice;
   GRAPHENE_REQUIRE_THROW( push_unsigned( issue ), fc::exception );
   GRAPHENE_REQUIRE_THROW( push_unsigned( htlc ), fc::exception );
   pass_pq1();
   set_memo_key_now( alice_id, alice_memo.get_public_key() );
   generate_block();

   // after HF-PQ1: only to the memo key of the recipient
   push_unsigned( issue );
   push_unsigned( htlc );
   push_unsigned( ot );                                   // bob -> alice, memo to alice
   auto wrong_issue = issue;
   wrong_issue.extensions.value.memo_v2 = to_alice;      // not bob's key
   GRAPHENE_REQUIRE_THROW( push_unsigned( wrong_issue ), fc::exception );
   auto wrong_ot = ot;
   wrong_ot.extensions.value.memo_v2 = memo;             // bob's key, but alice receives
   GRAPHENE_REQUIRE_THROW( push_unsigned( wrong_ot ), fc::exception );
   auto wrong_htlc = htlc;
   wrong_htlc.extensions.value.memo_v2 = to_alice;
   GRAPHENE_REQUIRE_THROW( push_unsigned( wrong_htlc ), fc::exception );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( htlc_v2_sha3_256 )
{ try {
   generate_blocks( HARDFORK_CORE_1468_TIME );
   generate_block();
   set_expiration( db, trx );
   set_htlc_committee_parameters();
   set_expiration( db, trx );
   ACTORS( (alice)(bob) );
   transfer( committee_account, alice_id, asset( 100000 * GRAPHENE_BLOCKCHAIN_PRECISION ) );
   transfer( committee_account, bob_id, asset( 100000 * GRAPHENE_BLOCKCHAIN_PRECISION ) );
   generate_block();

   const std::string secret = "pq-secret";
   const auto hash = htlc_algo_sha3_256::hash_of( secret.data(), secret.size() );
   BOOST_CHECK( hash.hash == fc::pq::sha3_256( secret.data(), secret.size() ) );
   BOOST_CHECK( hash.hash != fc::sha256::hash( secret ) );
   // serialized as 32 bytes after the variant tag
   const htlc_hash as_variant = hash;
   BOOST_CHECK_EQUAL( fc::raw::pack( as_variant ).size(), 33u );
   BOOST_CHECK( fc::raw::unpack<htlc_hash>( fc::raw::pack( as_variant ) ).get<htlc_algo_sha3_256>() == hash );

   htlc_create_operation create;
   create.from = alice_id;
   create.to = bob_id;
   create.amount = asset( 1000 );
   create.preimage_hash = hash;
   create.preimage_size = secret.size();
   create.claim_period_seconds = 3600;
   create.fee = db.current_fee_schedule().calculate_fee( create );

   // section 4: SHA3-256 preimage hashes only from HF-PQ1 on
   GRAPHENE_REQUIRE_THROW( push_unsigned( create ), fc::exception );
   pass_pq1();
   set_expiration( db, trx );
   const auto r = push_unsigned( create );
   const htlc_id_type htlc_id{ r.operation_results.front().get<object_id_type>() };
   generate_block();

   htlc_redeem_operation redeem;
   redeem.htlc_id = htlc_id;
   redeem.redeemer = bob_id;
   redeem.preimage = std::vector<char>( secret.begin(), secret.end() );
   redeem.fee = db.current_fee_schedule().calculate_fee( redeem );
   auto wrong = redeem;
   wrong.preimage.back() ^= 1;
   GRAPHENE_REQUIRE_THROW( push_unsigned( wrong ), fc::exception );
   const auto bob_before = get_balance( bob_id, asset_id_type() );
   push_unsigned( redeem );
   BOOST_CHECK_EQUAL( get_balance( bob_id, asset_id_type() ), bob_before + 1000 - redeem.fee.amount.value );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
