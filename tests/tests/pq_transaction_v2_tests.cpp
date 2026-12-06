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

// Protocol-level tests for v2 transactions (BSIP PQ-A section 4).

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/transaction_v2.hpp>
#include <graphene/protocol/transfer.hpp>
#include <graphene/protocol/exceptions.hpp>

#include <fc/io/raw.hpp>
#include <fc/io/json.hpp>

#include <map>

using namespace graphene::protocol;

namespace {

   struct v2_fixture
   {
      const chain_id_type chain_id = fc::sha256::hash( std::string( "pq-v2-test-chain" ) );
      const fc::pq::private_key lattice_key =
            fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_65, fc::sha256::hash( std::string( "v2-l" ) ) );
      const fc::pq::private_key hash_key =
            fc::pq::private_key::from_seed( fc::pq::scheme::slh_dsa_sha2_128f, fc::sha256::hash( std::string( "v2-h" ) ) );
      const fc::ecc::private_key ecdsa_key = fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "v2-e" ) ) );
      const fc::ecc::private_key other_ecdsa = fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "v2-o" ) ) );

      const account_id_type dual_account{ 100 };
      const account_id_type mixed_account{ 101 };
      std::map<account_id_type, authority> active;

      v2_fixture()
      {
         active[ dual_account ] = authority( 2, pq_commitment_key( lattice_key.get_public_key() ), 1,
                                                pq_commitment_key( hash_key.get_public_key() ), 1 );
         active[ mixed_account ] = authority( 2, public_key_type( ecdsa_key.get_public_key() ), 1,
                                                 pq_commitment_key( lattice_key.get_public_key() ), 1 );
      }

      signed_transaction_v2 make_trx( account_id_type from )const
      {
         transfer_operation op;
         op.from = from;
         op.to = account_id_type( 200 );
         op.amount = asset( 1000 );
         signed_transaction_v2 trx;
         trx.operations.emplace_back( op );
         trx.set_reference_block( block_id_type() );
         trx.set_expiration( fc::time_point_sec( 1700000000 ) );
         return trx;
      }

      void verify( const signed_transaction_v2& trx, const v2_signature_limits& limits = {} )const
      {
         auto get_active = [this]( account_id_type id ) -> const authority* {
            auto itr = active.find( id );
            return itr == active.end() ? nullptr : &itr->second;
         };
         auto get_owner = [get_active]( account_id_type id ) { return get_active( id ); };
         auto get_custom = []( account_id_type, const operation&, rejected_predicate_map* ) {
            return vector<authority>();
         };
         trx.verify_authority( chain_id, limits, get_active, get_owner, get_custom, true, true );
      }
   };

} // anonymous namespace

BOOST_FIXTURE_TEST_SUITE( pq_transaction_v2_tests, v2_fixture )

BOOST_AUTO_TEST_CASE( dual_family_signatures )
{
   auto trx = make_trx( dual_account );
   trx.sign( lattice_key, chain_id );
   trx.sign( hash_key, chain_id );
   BOOST_CHECK_NO_THROW( verify( trx ) );

   const auto keys = trx.get_signature_keys( chain_id, {} );
   BOOST_CHECK_EQUAL( keys.size(), 2u );
   BOOST_CHECK( keys.count( pq_commitment_key( lattice_key.get_public_key() ) ) );
   BOOST_CHECK( keys.count( pq_commitment_key( hash_key.get_public_key() ) ) );

   // one family alone is not enough for a dual-family authority
   auto lattice_only = make_trx( dual_account );
   lattice_only.sign( lattice_key, chain_id );
   BOOST_REQUIRE_THROW( verify( lattice_only ), tx_missing_active_auth );
   auto hash_only = make_trx( dual_account );
   hash_only.sign( hash_key, chain_id );
   BOOST_REQUIRE_THROW( verify( hash_only ), tx_missing_active_auth );

   // the order of the signatures does not matter
   auto reversed = make_trx( dual_account );
   reversed.sign( hash_key, chain_id );
   reversed.sign( lattice_key, chain_id );
   BOOST_CHECK_NO_THROW( verify( reversed ) );
}

BOOST_AUTO_TEST_CASE( mixed_ecdsa_and_pq )
{
   auto trx = make_trx( mixed_account );
   trx.sign( ecdsa_key, chain_id );
   trx.sign( lattice_key, chain_id );
   BOOST_CHECK_NO_THROW( verify( trx ) );

   // an unrelated extra signature is rejected as unnecessary
   auto extra = trx;
   extra.sign( other_ecdsa, chain_id );
   BOOST_CHECK_THROW( verify( extra ), fc::exception );
   auto extra_pq = trx;
   extra_pq.sign( hash_key, chain_id );
   BOOST_CHECK_THROW( verify( extra_pq ), fc::exception );
}

BOOST_AUTO_TEST_CASE( segregated_id_and_domain_separation )
{
   auto trx = make_trx( mixed_account );
   const auto id_before = trx.id();
   trx.sign( ecdsa_key, chain_id );
   trx.sign( lattice_key, chain_id );
   // the id does not depend on signatures
   BOOST_CHECK( trx.id() == id_before );
   BOOST_CHECK( trx.id() == static_cast<const transaction&>( trx ).id() );

   // v2 digest differs from the v1 digest and depends on the chain id
   signed_transaction v1( static_cast<const transaction&>( trx ) );
   BOOST_CHECK( trx.sig_digest_v2( chain_id ) != trx.digest() );
   BOOST_CHECK( trx.sig_digest_v2( chain_id ) != trx.sig_digest_v2( fc::sha256::hash( std::string( "other" ) ) ) );

   // a v1 ECDSA signature replayed as v2 recovers a different key: authority not satisfied
   v1.sign( ecdsa_key, chain_id );
   auto replayed = make_trx( mixed_account );
   replayed.signatures.emplace_back( v1.signatures.front() );
   replayed.sign( lattice_key, chain_id );
   BOOST_CHECK_THROW( verify( replayed ), fc::exception );

   // a v2 transaction signed for another chain fails
   auto other_chain = make_trx( mixed_account );
   other_chain.sign( ecdsa_key, fc::sha256::hash( std::string( "other" ) ) );
   other_chain.sign( lattice_key, fc::sha256::hash( std::string( "other" ) ) );
   BOOST_CHECK_THROW( verify( other_chain ), fc::exception );
}

BOOST_AUTO_TEST_CASE( invalid_and_duplicate_signatures )
{
   // duplicate PQ signature (signing is hedged, so the second signature differs, the key is the same)
   auto dup = make_trx( dual_account );
   dup.sign( lattice_key, chain_id );
   dup.sign( lattice_key, chain_id );
   dup.sign( hash_key, chain_id );
   BOOST_REQUIRE_THROW( dup.get_signature_keys( chain_id, {} ), tx_duplicate_sig );

   // tampered post-quantum signature
   auto bad = make_trx( dual_account );
   bad.sign( lattice_key, chain_id );
   bad.sign( hash_key, chain_id );
   {
      auto& p = bad.signatures[0].get<pq_signature>();
      auto data = p.signature.data();
      data[17] ^= 0x01;
      p.signature = fc::pq::signature( p.signature.get_scheme(), data );
   }
   BOOST_REQUIRE_THROW( bad.get_signature_keys( chain_id, {} ), tx_invalid_pq_signature );

   // a signature over a modified transaction
   auto modified = make_trx( dual_account );
   modified.sign( lattice_key, chain_id );
   modified.sign( hash_key, chain_id );
   modified.expiration += 1;
   BOOST_REQUIRE_THROW( modified.get_signature_keys( chain_id, {} ), tx_invalid_pq_signature );
}

BOOST_AUTO_TEST_CASE( limits_and_disabled_schemes )
{
   auto trx = make_trx( dual_account );
   trx.sign( lattice_key, chain_id );
   trx.sign( hash_key, chain_id );

   v2_signature_limits l;
   l.max_pq_signatures = 1;
   BOOST_CHECK_THROW( trx.get_signature_keys( chain_id, l ), fc::exception );
   l.max_pq_signatures = 2;
   l.max_signature_bytes = static_cast<uint32_t>( trx.signature_bytes() - 1 );
   BOOST_CHECK_THROW( trx.get_signature_keys( chain_id, l ), fc::exception );
   l.max_signature_bytes = static_cast<uint32_t>( trx.signature_bytes() );
   BOOST_CHECK_NO_THROW( trx.get_signature_keys( chain_id, l ) );

   // a signature of a disabled scheme makes the transaction invalid (PQ-B section 1)
   l.disabled_pq_schemes = { static_cast<uint8_t>( fc::pq::scheme::ml_dsa_65 ) };
   BOOST_CHECK_THROW( trx.get_signature_keys( chain_id, l ), fc::exception );

   // limits from chain parameters
   pq_chain_options o;
   o.max_pq_signatures_per_trx = 3;
   o.maximum_transaction_signature_size = 1000;
   o.disabled_pq_schemes = { 1 };
   const auto from = v2_signature_limits::from_options( o );
   BOOST_CHECK_EQUAL( from.max_pq_signatures, 3 );
   BOOST_CHECK_EQUAL( from.max_signature_bytes, 1000u );
   BOOST_CHECK( from.disabled_pq_schemes == o.disabled_pq_schemes );
   const auto defaults = v2_signature_limits::from_options( fc::optional<pq_chain_options>() );
   BOOST_CHECK_EQUAL( defaults.max_pq_signatures, 16 );
   BOOST_CHECK_EQUAL( defaults.max_signature_bytes, 65536u );

   // the signature size limit is far above a dual-family pair, the default payload limit is not
   BOOST_TEST_MESSAGE( "dual-family signature bytes: " << trx.signature_bytes() );
   BOOST_CHECK_LT( trx.signature_bytes(), 65536u );

   // fees per scheme
   const auto per_scheme = trx.pq_signatures_per_scheme();
   BOOST_CHECK_EQUAL( per_scheme.size(), 2u );
   pq_fee_parameters fees;
   fees.default_fee = 7;
   BOOST_CHECK_EQUAL( pq_signature_fee( per_scheme, fees ).value, 14 );
}

BOOST_AUTO_TEST_CASE( serialization )
{
   auto trx = make_trx( mixed_account );
   trx.sign( ecdsa_key, chain_id );
   trx.sign( lattice_key, chain_id );

   const auto packed = fc::raw::pack( trx );
   const auto back = fc::raw::unpack<signed_transaction_v2>( packed );
   BOOST_CHECK( back.id() == trx.id() );
   BOOST_CHECK_EQUAL( back.signatures.size(), 2u );
   BOOST_CHECK_NO_THROW( verify( back ) );

   const auto json = fc::json::to_string( trx );
   const auto from_json = fc::json::from_string( json ).as<signed_transaction_v2>( 200 );
   BOOST_CHECK( from_json.id() == trx.id() );
   BOOST_CHECK_NO_THROW( verify( from_json ) );

   // truncated input fails cleanly
   std::vector<char> truncated( packed.begin(), packed.end() - 100 );
   BOOST_CHECK_THROW( fc::raw::unpack<signed_transaction_v2>( truncated ), fc::exception );
}

BOOST_AUTO_TEST_SUITE_END()
