#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include <array>
#include <vector>
#include <string>
#include <sstream>
#include <fstream>
#include <cstring>

using graphene::protocol::pq_signature_store;

namespace {

std::string to_hex( const std::vector<unsigned char>& v )
{
   static const char hex[] = "0123456789abcdef";
   std::string out;
   out.reserve( v.size() * 2 );
   for( unsigned char c : v )
   {
      out += hex[ ( c >> 4 ) & 0xF ];
      out += hex[ c & 0xF ];
   }
   return out;
}

std::string to_hex( const fc::sha256& h )
{
   return to_hex( std::vector<unsigned char>( h.data(), h.data() + h.data_size() ) );
}

std::string to_hex( const std::vector<char>& v )
{
   return to_hex( std::vector<unsigned char>( v.begin(), v.end() ) );
}

template< size_t N >
std::string to_hex( const std::array<unsigned char, N>& v )
{
   return to_hex( std::vector<unsigned char>( v.begin(), v.end() ) );
}

// Decode a hex string into raw bytes. Used to turn the committed ML-DSA-87
// signature (hex in the fixture) back into bytes for verification.
std::vector<char> hex_to_bytes( const std::string& hex )
{
   auto hval = []( char c ) -> unsigned char
   {
      if( c >= '0' && c <= '9' ) return c - '0';
      if( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
      if( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
      return 0;
   };
   std::vector<char> out;
   out.reserve( hex.size() / 2 );
   for( size_t i = 0; i + 1 < hex.size(); i += 2 )
      out.push_back( static_cast<char>( ( hval( hex[i] ) << 4 ) | hval( hex[i + 1] ) ) );
   return out;
}

} // namespace

// EVID-9: cross-repo golden wire vector for PQ digest.
//
// Case A (tag 0, ML-DSA-87):
//   _pq_leg_digest = SHA-256(varint(18) || "BTS-PQ-HYBRID/v1" || chain_id || tx_digest)
//   per_key_digest = SHA-256(_pq_leg_digest || key_ref)                (32 bytes)
//   mldsa_signature = ML-DSA-87.sign(per_key_digest)                   (4627 bytes, hedged)
//
// Case B (tag 3, Hybrid):
//   classical_sig = secp256k1 compact signature over tx_digest         (65 bytes)
//   hybrid_leg_digest = SHA-384("BTS-PQ-HYBRID/v1" || chain_id ||
//                               tx_digest || classical_sig || key_ref) (48 bytes)
//   mldsa_signature = ML-DSA-87.sign(hybrid_leg_digest)                (4627 bytes, hedged)
//
// The ML-DSA-87 signatures are hedged (OpenSSL FIPS 204 hedged signing), so
// they are non-deterministic: this test does NOT regenerate or overwrite the
// fixture. It recomputes the deterministic digests, pins them byte-identical
// against the committed fixture, and verifies the committed signatures over
// the recomputed messages using the committed public key. JS and Python assert
// equality against the committed fixture bytes; they do not re-derive.
//
// The fixture is the C++ ground truth, generated once from this same
// construction and committed at
//   tests/fixtures/wire/pq_digest_golden.json
// and vendored verbatim to bitshares-js and python-bitshares test fixtures.
BOOST_AUTO_TEST_CASE( pq_digest_golden_vector )
{
   // ---- Fixed inputs (deterministic) ----
   const fc::sha256 chain_id = fc::sha256::hash( "EVID-9 chain id for golden vector" );
   const fc::sha256 tx_digest =
      fc::sha256::hash( "EVID-9 tx digest for golden vector" );
   const fc::sha256 key_ref = fc::sha256::hash( "EVID-9 key ref for golden vector" );

   // ML-DSA-87 keypair from a fixed seed (FIPS 204 deterministic keygen).
   std::array<unsigned char, 32> seed{};
   fc::sha256 seed_hash = fc::sha256::hash( "EVID-9 ML-DSA-87 seed" );
   std::memcpy( seed.data(), seed_hash.data(), 32 );
   fc::mldsa87_private_key sk = fc::mldsa87_private_key::from_seed( seed );
   fc::mldsa87_public_key pk = sk.public_key();
   const std::string pk_hex = to_hex( pk.data() );

   // ---- Case A: tag 0 ML-DSA-87 (deterministic digest) ----
   // _pq_leg_digest mirrors transaction::pq_leg_digest() (legacy format, no pq_gated fields).
   fc::sha256::encoder enc_a;
   fc::raw::pack( enc_a, std::string( "BTS-PQ-HYBRID/v1" ) );
   fc::raw::pack( enc_a, chain_id );
   fc::raw::pack( enc_a, tx_digest );
   const fc::sha256 pq_leg_digest = enc_a.result();

   // per_key_digest mirrors check_authority() per-key digest (raw concat, no length prefix).
   fc::sha256::encoder enc_b;
   fc::raw::pack( enc_b, pq_leg_digest );
   fc::raw::pack( enc_b, key_ref );
   const fc::sha256 per_key_digest = enc_b.result();
   const std::string per_key_digest_hex = to_hex( per_key_digest );

   std::vector<char> msg_a( per_key_digest.data(),
                            per_key_digest.data() + per_key_digest.data_size() );

   // ---- Case B: tag 3 Hybrid (deterministic classical sig + hybrid digest) ----
   // Classical secp256k1 compact signature over tx_digest (deterministic via regenerate).
   fc::ecc::private_key classical_sk =
      fc::ecc::private_key::regenerate( fc::sha256::hash( "EVID-9 classical key" ) );
   const fc::ecc::compact_signature cs = classical_sk.sign_compact( tx_digest );
   std::vector<unsigned char> classical_sig( cs.data(), cs.data() + 65 );
   const std::string classical_sig_hex = to_hex( classical_sig );

   // hybrid_leg_digest = SHA-384(domain || chain_id || tx_digest || classical_sig || key_ref).
   std::vector<char> classical_sig_char( classical_sig.begin(), classical_sig.end() );
   const std::array<unsigned char, 48> hyb_full =
      pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, classical_sig_char, key_ref );
   const std::string hyb_hex = to_hex( std::vector<unsigned char>( hyb_full.begin(),
                                                                    hyb_full.end() ) );

   std::vector<char> msg_b( hyb_full.begin(), hyb_full.end() );

   // ---- Read the committed C++ ground-truth fixture ----
   const std::string fixture_path = "fixtures/wire/pq_digest_golden.json";
   std::ifstream in( fixture_path );
   BOOST_REQUIRE( in.is_open() );
   std::stringstream buffer;
   buffer << in.rdbuf();
   const fc::variant v = fc::json::from_string( buffer.str() );

   // ---- Assert deterministic fields byte-identical to the fixture ----
   BOOST_CHECK_EQUAL( v["evid"].as_string(), std::string( "EVID-9" ) );
   BOOST_CHECK_EQUAL( v["chain_id_hex"].as_string(), to_hex( chain_id ) );
   BOOST_CHECK_EQUAL( v["tx_digest_hex"].as_string(), to_hex( tx_digest ) );
   BOOST_CHECK_EQUAL( v["key_ref_hex"].as_string(), to_hex( key_ref ) );
   BOOST_CHECK_EQUAL( v["ml_dsa_seed_hex"].as_string(), to_hex( seed ) );
   BOOST_CHECK_EQUAL( v["ml_dsa_public_key_hex"].as_string(), pk_hex );

   // Case A (tag 0).
   BOOST_CHECK_EQUAL( v["case_a_tag_0"]["tag"].as_uint64(), 0u );
   BOOST_CHECK_EQUAL( v["case_a_tag_0"]["per_key_digest_hex"].as_string(),
                      per_key_digest_hex );
   BOOST_CHECK_EQUAL( v["case_a_tag_0"]["per_key_digest_hex"].as_string().size(),
                      64u ); // 32 bytes

   // Case B (tag 3).
   BOOST_CHECK_EQUAL( v["case_b_tag_3"]["tag"].as_uint64(), 3u );
   BOOST_CHECK_EQUAL( v["case_b_tag_3"]["classical_sig_hex"].as_string(),
                      classical_sig_hex );
   BOOST_CHECK_EQUAL( v["case_b_tag_3"]["hybrid_leg_digest_hex"].as_string(),
                      hyb_hex );
   BOOST_CHECK_EQUAL( v["case_b_tag_3"]["classical_sig_hex"].as_string().size(),
                      130u ); // 65 bytes
   BOOST_CHECK_EQUAL( v["case_b_tag_3"]["hybrid_leg_digest_hex"].as_string().size(),
                      96u ); // 48 bytes

   // ---- Verify the committed ML-DSA-87 signatures over recomputed messages ----
   const std::vector<char> sig_a =
      hex_to_bytes( v["case_a_tag_0"]["mldsa_signature_hex"].as_string() );
   BOOST_CHECK_EQUAL( sig_a.size(), fc::ML_DSA_87_SIGNATURE_SIZE );
   BOOST_CHECK( mldsa87_verify( pk, msg_a, sig_a ) );

   const std::vector<char> sig_b =
      hex_to_bytes( v["case_b_tag_3"]["mldsa_signature_hex"].as_string() );
   BOOST_CHECK_EQUAL( sig_b.size(), fc::ML_DSA_87_SIGNATURE_SIZE );
   BOOST_CHECK( mldsa87_verify( pk, msg_b, sig_b ) );
}
