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


// Published test vectors for integrators (plan section 8.4): key commitments, v2 transaction
// serialization and digest, dual-family signatures and the memo v2 hybrid KEM. The vectors live in
// tests/pq_vectors/bitshares_pq_vectors.json. This test recomputes every deterministic value and
// checks the others (randomized signatures and the sealed memo) by verification.
//
// To regenerate the file (new signatures and a new sealed memo), run
//    GRAPHENE_PQ_VECTORS_WRITE=1 chain_test -t pq_vector_tests

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/exceptions.hpp>
#include <graphene/protocol/pq.hpp>
#include <graphene/protocol/pq_memo.hpp>
#include <graphene/protocol/transaction_v2.hpp>
#include <graphene/protocol/transfer.hpp>

#include <fc/crypto/hex.hpp>
#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include <cstdlib>

using namespace graphene::protocol;

namespace {

   const uint32_t max_depth = 20;

   std::string hex( const std::vector<char>& v ) { return fc::to_hex( v ); }

   template<typename T>
   std::string packed_hex( const T& v ) { return hex( fc::raw::pack( v ) ); }

   fc::sha256 label_hash( const std::string& label ) { return fc::sha256::hash( "BTS-PQ-VECTORS/" + label ); }

   chain_id_type vector_chain_id() { return label_hash( "chain-id" ); }

   fc::pq::private_key vector_key( fc::pq::scheme s )
   {
      return fc::pq::private_key::from_seed( s, label_hash( fc::pq::get_scheme_info( s ).name ) );
   }

   fc::ecc::private_key vector_ecdsa_key() { return fc::ecc::private_key::regenerate( label_hash( "secp256k1" ) ); }

   std::vector<char> vector_master_seed()
   {
      const auto h = label_hash( "memo-master-seed" );
      return std::vector<char>( h.data(), h.data() + h.data_size() );
   }

   signed_transaction_v2 vector_transaction()
   {
      transfer_operation op;
      op.fee = asset( 120000 );
      op.from = account_id_type( 1000 );
      op.to = account_id_type( 1001 );
      op.amount = asset( 5000000 );
      signed_transaction_v2 trx;
      trx.operations.push_back( op );
      trx.ref_block_num = 4660;
      trx.ref_block_prefix = 0x12345678;
      trx.expiration = fc::time_point_sec( 1800000000 );
      return trx;
   }

   /// Everything that is recomputed: commitments, transaction, digest, KEM encapsulation
   fc::mutable_variant_object deterministic_part()
   {
      fc::mutable_variant_object out;
      out( "chain_id", vector_chain_id().str() );

      fc::variants commitments;
      for( const auto s : fc::pq::supported_schemes() )
      {
         const auto key = vector_key( s );
         const auto& info = fc::pq::get_scheme_info( s );
         const public_key_type c = pq_commitment_key( key.get_public_key() );
         commitments.emplace_back( fc::mutable_variant_object()
               ( "scheme", info.name )( "scheme_id", static_cast<uint32_t>( s ) )
               ( "seed", key.get_seed().str() )
               ( "public_key", hex( key.get_public_key().data() ) )
               ( "commitment_hex", packed_hex( c ) )
               ( "commitment_text", std::string( c ) ) );
      }
      out( "commitments", commitments );

      const auto trx = vector_transaction();
      const transaction& body = trx;
      out( "transaction", fc::mutable_variant_object()
            ( "json", fc::variant( body, max_depth ) )
            ( "packed_hex", packed_hex( body ) )
            ( "id", body.id().str() )
            ( "v2_digest", trx.sig_digest_v2( vector_chain_id() ).str() ) );

      const auto recipient = fc::pq::hybrid::private_key::derive( vector_master_seed(), "memo", 0 );
      const auto eph = label_hash( "memo-ecdh-ephemeral" );
      const auto m_hash = label_hash( "memo-mlkem-m" );
      std::array<unsigned char, 32> m{};
      std::copy( m_hash.data(), m_hash.data() + 32, reinterpret_cast<char*>( m.data() ) );
      const auto enc = fc::pq::detail::hybrid_encapsulate_derand( recipient.get_public_key(), eph, m );
      fc::variants cts;
      for( const auto& c : enc.ciphertexts )
         cts.emplace_back( fc::mutable_variant_object()( "component", static_cast<uint32_t>( c.id ) )
                                                        ( "data", hex( c.data ) ) );
      out( "hybrid_kem", fc::mutable_variant_object()
            ( "master_seed", hex( vector_master_seed() ) )
            ( "role", "memo" )( "index", 0 )
            ( "recipient_public_key", fc::variant( recipient.get_public_key(), max_depth ) )
            ( "recipient_commitment", recipient.get_public_key().commitment().str() )
            ( "ecdh_ephemeral_secret", eph.str() )
            ( "mlkem_m", m_hash.str() )
            ( "ciphertexts", cts )
            ( "key", fc::to_hex( reinterpret_cast<const char*>( enc.key.data() ), enc.key.size() ) ) );
      return out;
   }

   /// Randomized values, written once: a dual-family v2 transaction and a sealed memo
   fc::mutable_variant_object generate_randomized_part()
   {
      auto trx = vector_transaction();
      trx.sign( vector_ecdsa_key(), vector_chain_id() );
      trx.sign( vector_key( fc::pq::scheme::ml_dsa_65 ), vector_chain_id() );
      trx.sign( vector_key( fc::pq::scheme::slh_dsa_sha2_128f ), vector_chain_id() );

      const auto recipient = fc::pq::hybrid::private_key::derive( vector_master_seed(), "memo", 0 );
      const auto sender = fc::pq::hybrid::private_key::derive( vector_master_seed(), "memo", 1 );
      const std::string text = "post-quantum memo test vector";
      const auto memo = seal_memo_v2( vector_chain_id(), sender.get_public_key(), recipient.get_public_key(), text );

      fc::mutable_variant_object out;
      out( "signed_transaction_v2", fc::mutable_variant_object()
            ( "json", fc::variant( trx, max_depth ) )
            ( "packed_hex", packed_hex( trx ) ) );
      out( "memo_v2", fc::mutable_variant_object()
            ( "sender_public_key", fc::variant( sender.get_public_key(), max_depth ) )
            ( "aad_hex", hex( memo_v2_aad( vector_chain_id(), memo.from, memo.to ) ) )
            ( "memo", fc::variant( memo, max_depth ) )
            ( "plaintext", text ) );
      return out;
   }

   std::string vectors_file() { return GRAPHENE_PQ_VECTORS_FILE; }

} // anonymous namespace

BOOST_AUTO_TEST_SUITE( pq_vector_tests )

BOOST_AUTO_TEST_CASE( published_vectors )
{ try {
   if( std::getenv( "GRAPHENE_PQ_VECTORS_WRITE" ) != nullptr )
   {
      fc::mutable_variant_object file;
      file( "description", "BitShares post-quantum test vectors (plan section 8.4). Hex strings are lowercase; "
                           "packed_hex is the canonical binary serialization. See README.md." );
      file( "version", 1 );
      file( "deterministic", deterministic_part() );
      file( "randomized", generate_randomized_part() );
      fc::json::save_to_file( fc::variant( file, max_depth ), vectors_file(), true );
      BOOST_TEST_MESSAGE( "Wrote " + vectors_file() );
   }

   const auto file = fc::json::from_file( vectors_file() ).get_object();
   BOOST_CHECK_EQUAL( file["version"].as_uint64(), 1u );

   // 1. every deterministic value is recomputed exactly
   const fc::variant_object expected = fc::variant( deterministic_part(), max_depth ).get_object();
   const auto& published = file["deterministic"].get_object();
   BOOST_CHECK_EQUAL( published.size(), expected.size() );
   for( const auto& entry : expected )
      BOOST_CHECK_MESSAGE( published.contains( entry.key().c_str() )
                           && fc::json::to_string( published[entry.key()] ) == fc::json::to_string( entry.value() ),
                           "deterministic." + entry.key() + " differs from the recomputed value" );

   const auto chain_id = vector_chain_id();
   const auto& rnd = file["randomized"].get_object();

   // 2. the dual-family v2 transaction: wire form, body and the keys its signatures provide
   {
      const auto& v = rnd["signed_transaction_v2"].get_object();
      std::vector<char> packed( v["packed_hex"].as_string().size() / 2 );
      BOOST_REQUIRE_EQUAL( fc::from_hex( v["packed_hex"].as_string(), packed.data(), packed.size() ), packed.size() );
      const auto trx = fc::raw::unpack<signed_transaction_v2>( packed );
      BOOST_CHECK_EQUAL( packed_hex( trx ), v["packed_hex"].as_string() );
      const auto from_json = v["json"].as<signed_transaction_v2>( max_depth );
      BOOST_CHECK_EQUAL( packed_hex( from_json ), v["packed_hex"].as_string() );
      BOOST_CHECK_EQUAL( packed_hex( static_cast<const transaction&>( trx ) ),
                         packed_hex( static_cast<const transaction&>( vector_transaction() ) ) );

      const auto keys = trx.get_signature_keys( chain_id, v2_signature_limits::unlimited() );
      const flat_set<public_key_type> expected_keys = {
            public_key_type( vector_ecdsa_key().get_public_key() ),
            pq_commitment_key( vector_key( fc::pq::scheme::ml_dsa_65 ).get_public_key() ),
            pq_commitment_key( vector_key( fc::pq::scheme::slh_dsa_sha2_128f ).get_public_key() ) };
      BOOST_CHECK( keys == expected_keys );

      // a modified signature is rejected
      auto bad = trx;
      for( auto& s : bad.signatures )
         if( s.is_type<pq_signature>() )
         {
            auto& p = s.get<pq_signature>();
            std::vector<char> data = p.signature.data();
            data[10] ^= 1;
            p.signature = fc::pq::signature( p.signature.get_scheme(), data );
            break;
         }
      BOOST_CHECK_THROW( bad.get_signature_keys( chain_id, v2_signature_limits::unlimited() ), tx_invalid_pq_signature );
   }

   // 3. the sealed memo opens to the plaintext with the derived recipient key
   {
      const auto& v = rnd["memo_v2"].get_object();
      const auto memo = v["memo"].as<memo_data_v2>( max_depth );
      const auto recipient = fc::pq::hybrid::private_key::derive( vector_master_seed(), "memo", 0 );
      const auto sender = fc::pq::hybrid::private_key::derive( vector_master_seed(), "memo", 1 );
      BOOST_CHECK( memo.to == recipient.get_public_key().commitment() );
      BOOST_CHECK( memo.from == sender.get_public_key().commitment() );
      BOOST_CHECK_EQUAL( hex( memo_v2_aad( chain_id, memo.from, memo.to ) ), v["aad_hex"].as_string() );
      BOOST_CHECK_EQUAL( open_memo_v2( chain_id, recipient, memo ), v["plaintext"].as_string() );
      auto modified = memo;
      modified.message.ciphertext[0] ^= 1;
      BOOST_CHECK_THROW( open_memo_v2( chain_id, recipient, modified ), fc::exception );
   }
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
