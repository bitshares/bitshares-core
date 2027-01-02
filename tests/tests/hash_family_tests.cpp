#include <boost/test/unit_test.hpp>

#include <fc/crypto/hash_family.hpp>
#include <fc/crypto/sha256.hpp>

#include <vector>
#include <string>
#include <algorithm>

inline bool vectors_equal( const std::vector<char>& a, const std::vector<char>& b )
{
   if( a.size() != b.size() ) return false;
   return std::equal( a.begin(), a.end(), b.begin() );
}

BOOST_AUTO_TEST_SUITE( hash_family_tests )

BOOST_AUTO_TEST_CASE( recovery_commitment_uses_two_families )
{
   std::vector<char> data = { 't', 'e', 's', 't', '-', 'd', 'a', 't', 'a' };

   auto ab = fc::commitment_hash( data, fc::hash_family::sha2, fc::hash_family::sha3 );
   auto ba = fc::commitment_hash( data, fc::hash_family::sha3, fc::hash_family::sha2 );

   BOOST_CHECK( !vectors_equal( ab, ba ) );
   BOOST_CHECK_EQUAL( ab.size(), 64u );
   BOOST_CHECK_EQUAL( ba.size(), 64u );

   auto ab2 = fc::commitment_hash( data, fc::hash_family::sha2, fc::hash_family::sha3 );
   BOOST_CHECK( vectors_equal( ab, ab2 ) );
}

BOOST_AUTO_TEST_CASE( changing_family_changes_output )
{
   std::vector<char> data = { 's', 'e', 'p', 'a', 'r', 'a', 't', 'e' };

   auto sha2_sha3 = fc::commitment_hash( data, fc::hash_family::sha2, fc::hash_family::sha3 );
   auto sha2_sha2 = fc::commitment_hash( data, fc::hash_family::sha2, fc::hash_family::sha2 );
   auto sha3_sha3 = fc::commitment_hash( data, fc::hash_family::sha3, fc::hash_family::sha3 );

   BOOST_CHECK( !vectors_equal( sha2_sha3, sha2_sha2 ) );
   BOOST_CHECK( !vectors_equal( sha2_sha3, sha3_sha3 ) );

   std::vector<char> other_data = { 'd', 'i', 'f', 'f', 'e', 'r', 'e', 'n', 't' };
   auto other_hash = fc::commitment_hash( other_data, fc::hash_family::sha2, fc::hash_family::sha3 );
   BOOST_CHECK( !vectors_equal( sha2_sha3, other_hash ) );
}

BOOST_AUTO_TEST_CASE( slhdsa_sha2_pairing_uses_sha3_commitments )
{
   std::vector<char> slhdsa_key( 64, 0x42 );

   auto commitment = fc::commitment_hash(
      slhdsa_key, fc::hash_family::sha2, fc::hash_family::sha3 );

   BOOST_CHECK_EQUAL( commitment.size(), 64u );

   std::vector<char> first_half( commitment.begin(), commitment.begin() + 32 );
   std::vector<char> second_half( commitment.begin() + 32, commitment.end() );
   BOOST_CHECK( !vectors_equal( first_half, second_half ) );
}

BOOST_AUTO_TEST_SUITE_END()
