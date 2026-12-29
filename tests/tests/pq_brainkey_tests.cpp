/*
 * BTS-PQ-1 BSIP-138: deterministic PQ key derivation from a brainkey.
 *
 * Golden vectors are shared with bitshares-js and python-bitshares under
 * build/fixtures/BSIP-138-3.3-brainkey-derivation-*.json. The brainkey is the
 * plain UTF-8 phrase; the chain id is the BitShares mainnet chain id.
 */

#include <boost/test/unit_test.hpp>

#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/hex.hpp>
#include <string>
#include <vector>

using namespace fc;

namespace {

const std::string BRAINKEY =
   "abandon abandon abandon abandon abandon abandon abandon abandon "
   "abandon abandon abandon abandon abandon abandon abandon about";

std::vector<char> from_hex_vec( const std::string& h )
{
   std::vector<char> out( h.size() / 2 );
   size_t n = fc::from_hex( h, out.data(), out.size() );
   out.resize( n );
   return out;
}

std::vector<char> derive_seed( const std::string& role, size_t len )
{
   std::vector<char> bk( BRAINKEY.begin(), BRAINKEY.end() );
   std::vector<char> chain = from_hex_vec(
      "4018d7844c78f6a6c41c6a552b898022310fc5dec06da467ee7905a8dad512c8" );
   std::vector<char> mldsa_seed, mlkem_seed;
   fc::derive_pq_keys_from_brainkey( bk, chain, 0, role, {}, mldsa_seed, mlkem_seed );
   return len == 32 ? mldsa_seed : mlkem_seed;
}

} // namespace

BOOST_AUTO_TEST_CASE( bsip138_owner_seeds_match_fixture )
{
   BOOST_CHECK_EQUAL( fc::to_hex( derive_seed( "owner", 32 ) ),
      "14fedf595d21e51ec6a02858632528506d3a682b819e86bd924c7569e6085766" );
   BOOST_CHECK_EQUAL( fc::to_hex( derive_seed( "owner", 64 ) ),
      "14fedf595d21e51ec6a02858632528506d3a682b819e86bd924c7569e6085766"
      "6921e3ec94378ab2c8d3af52e4d68ed54916eadbba74e060b4b3a972391a8511" );
}

BOOST_AUTO_TEST_CASE( bsip138_active_seeds_match_fixture )
{
   BOOST_CHECK_EQUAL( fc::to_hex( derive_seed( "active", 32 ) ),
      "88478a6d9ed812baa8b10566db1efd9c6d80f4921294742a9fc473db596338c8" );
   BOOST_CHECK_EQUAL( fc::to_hex( derive_seed( "active", 64 ) ),
      "88478a6d9ed812baa8b10566db1efd9c6d80f4921294742a9fc473db596338c8"
      "437a0ae16e8db98ab337413d552b71825e53497c96170c94d0fd0e29b13540b8" );
}

BOOST_AUTO_TEST_CASE( bsip138_memo_seeds_match_fixture )
{
   BOOST_CHECK_EQUAL( fc::to_hex( derive_seed( "memo", 32 ) ),
      "f8b7b83d2b59d28f94ad930d3c62b015fd2f38a0389aba6c4acb4ab8996105fe" );
   BOOST_CHECK_EQUAL( fc::to_hex( derive_seed( "memo", 64 ) ),
      "f8b7b83d2b59d28f94ad930d3c62b015fd2f38a0389aba6c4acb4ab8996105fe"
      "2b76cf47d88d4a789250ba3e679c7298fd7820986f5ad8532f71a67707230b5e" );
}

BOOST_AUTO_TEST_CASE( bsip138_roles_are_separated )
{
   BOOST_CHECK_NE( fc::to_hex( derive_seed( "owner", 32 ) ),
                   fc::to_hex( derive_seed( "active", 32 ) ) );
   BOOST_CHECK_NE( fc::to_hex( derive_seed( "active", 32 ) ),
                   fc::to_hex( derive_seed( "memo", 32 ) ) );
   BOOST_CHECK_NE( fc::to_hex( derive_seed( "owner", 32 ) ),
                   fc::to_hex( derive_seed( "memo", 32 ) ) );
}

// Regression: HKDF-SHA-384 must emit more than one hash block (64-byte ML-KEM
// seed). The previous implementation rejected output_len > 48.
BOOST_AUTO_TEST_CASE( hkdf_sha384_emits_64_bytes )
{
   std::vector<char> ikm( 32, '\x01' );
   std::vector<char> salt( 32, '\x02' );
   std::vector<char> info( 4, '\x03' );
   std::vector<char> out = fc::hkdf_sha384( ikm, salt, info, 64 );
   BOOST_CHECK_EQUAL( out.size(), 64u );
   BOOST_CHECK( out != std::vector<char>( 64, '\0' ) );
}

BOOST_AUTO_TEST_CASE( bsip138_account_index_changes_keys )
{
   std::vector<char> bk( BRAINKEY.begin(), BRAINKEY.end() );
   std::vector<char> chain = from_hex_vec(
      "4018d7844c78f6a6c41c6a552b898022310fc5dec06da467ee7905a8dad512c8" );
   std::vector<char> s0a, s0b, s1a, s1b;
   fc::derive_pq_keys_from_brainkey( bk, chain, 0, "owner", {}, s0a, s0b );
   fc::derive_pq_keys_from_brainkey( bk, chain, 1, "owner", {}, s1a, s1b );
   BOOST_CHECK_NE( fc::to_hex( s0a ), fc::to_hex( s1a ) );
   BOOST_CHECK_NE( fc::to_hex( s0b ), fc::to_hex( s1b ) );
}

//------------------------------------------------------------------------------
// EVID-4 / AX-R16: NFC normalization — NFC and NFD forms derive identical keys.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( bsip138_nfc_normalized_brainkey_derives_same_seed )
{
   // NFC form: "CAFÉ" where É is precomposed U+00C9
   std::vector<char> bk_nfc = { 'C', 'A', 'F', (char)0xC3, (char)0x89 };
   // NFD form: "CAFE" + combining acute U+0301
   std::vector<char> bk_nfd = { 'C', 'A', 'F', 'E', (char)0xCC, (char)0x81 };

   std::vector<char> chain = from_hex_vec(
      "4018d7844c78f6a6c41c6a552b898022310fc5dec06da467ee7905a8dad512c8" );

   std::vector<char> s_nfc_a, s_nfc_b, s_nfd_a, s_nfd_b;
   fc::derive_pq_keys_from_brainkey( bk_nfc, chain, 0, "owner", {}, s_nfc_a, s_nfc_b );
   fc::derive_pq_keys_from_brainkey( bk_nfd, chain, 0, "owner", {}, s_nfd_a, s_nfd_b );

   // NFC and NFD forms of the same phrase must produce identical seeds.
   BOOST_CHECK_EQUAL( fc::to_hex( s_nfc_a ), fc::to_hex( s_nfd_a ) );
   BOOST_CHECK_EQUAL( fc::to_hex( s_nfc_b ), fc::to_hex( s_nfd_b ) );
}
