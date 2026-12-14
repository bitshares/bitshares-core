/**
 * WP-C2 Task WP-C2-4 — PQ address auth tests
 *
 * Tests PQ address authentication per BSIP-137 / Spec:
 *   - Authority with both address auths and PQ key auths
 *   - num_auths() includes PQ key count
 *   - operator== compares pq_key_auths
 *   - clear() clears pq_key_auths
 *   - legacy_to_canonical / canonical_to_legacy migration
 *   - Mixed classical/address/PQ authority weight calculation
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_key.hpp>

#include <vector>
#include <string>

using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( pq_address_auth_tests )

//------------------------------------------------------------------------------
// Test: authority with both address auths and PQ key auths
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( authority_with_address_and_pq_auths )
{
   authority auth;
   auth.set_weight_threshold(100);

   // Add classical address auth
   address addr;
   auth.address_auths[addr] = 40;

   // Add PQ key auth
   std::vector<char> pq_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   pq_public_key_type pq_key( 0, pq_key_data );
   auth.add_authority( pq_key, 60 );

   BOOST_CHECK_EQUAL( auth.address_auths.size(), 1 );
   BOOST_CHECK_EQUAL( auth.pq_key_auths.value.size(), 1 );
   BOOST_CHECK_EQUAL( auth.weight_threshold(), 100 );

   // Total weight: 40 (address) + 60 (PQ) = 100 >= threshold 100
   uint64_t total = 0;
   for( const auto& kv : auth.address_auths ) total += kv.second;
   for( const auto& kv : auth.pq_key_auths.value ) total += kv.second;
   BOOST_CHECK_EQUAL( total, 100 );
}

//------------------------------------------------------------------------------
// Test: num_auths() includes PQ key count
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( num_auths_includes_pq_keys )
{
   authority auth;
   auth.set_weight_threshold(1);

   // Add two PQ keys
   std::vector<char> key1_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   std::vector<char> key2_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
   pq_public_key_type key1( 0, key1_data );
   pq_public_key_type key2( 0, key2_data );
   auth.add_authority( key1, 1 );
   auth.add_authority( key2, 1 );

   BOOST_CHECK_EQUAL( auth.num_auths(), 2 );

   // Add a classical key
   auth.add_authority( public_key_type(), 1 );
   BOOST_CHECK_EQUAL( auth.num_auths(), 3 );
}

//------------------------------------------------------------------------------
// Test: operator== compares pq_key_auths
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( authority_equality_compares_pq_keys )
{
   authority a, b;
   a.set_weight_threshold(1);
   b.set_weight_threshold(1);

   std::vector<char> pq_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   pq_public_key_type pq_key( 0, pq_key_data );

   a.add_authority( pq_key, 1 );
   b.add_authority( pq_key, 1 );

   BOOST_CHECK( a == b );

   // Different PQ key -> not equal
   std::vector<char> other_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x43 );
   pq_public_key_type other_key( 0, other_key_data );
   authority c;
   c.set_weight_threshold(1);
   c.add_authority( other_key, 1 );
   BOOST_CHECK( a != c );
}

//------------------------------------------------------------------------------
// Test: clear() clears pq_key_auths
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( authority_clear_clears_pq_keys )
{
   authority auth;
   auth.set_weight_threshold(1);

   std::vector<char> pq_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   pq_public_key_type pq_key( 0, pq_key_data );
   auth.add_authority( pq_key, 1 );

   BOOST_CHECK_EQUAL( auth.pq_key_auths.value.size(), 1 );

   auth.clear();
   BOOST_CHECK_EQUAL( auth.pq_key_auths.value.size(), 0 );
   BOOST_CHECK_EQUAL( auth.weight_threshold(), 0 );
}

//------------------------------------------------------------------------------
// Test: legacy_to_canonical does not affect pq_key_auths (PQ keys lost only
//       during wire serialization via pq_gated zero bytes)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( legacy_to_canonical_does_not_clear_pq_keys )
{
   authority auth;
   auth.set_weight_threshold(50);

   std::vector<char> pq_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   pq_public_key_type pq_key( 0, pq_key_data );
   auth.add_authority( pq_key, 50 );

   // Store canonical state before migration
   uint64_t canonical_threshold = auth.weight_threshold();
   size_t pq_key_count_before = auth.pq_key_auths.value.size();

   // Migrate to legacy and back
   auth.canonical_to_legacy();
   auth.legacy_to_canonical();

   // PQ keys persist in memory through migration functions
   // (they are only lost during legacy wire serialization)
   BOOST_CHECK_EQUAL( auth.pq_key_auths.value.size(), pq_key_count_before );
   BOOST_CHECK_EQUAL( auth.weight_threshold(), canonical_threshold );
}

//------------------------------------------------------------------------------
// Test: canonical_to_legacy truncates threshold, keeps pq_key_auths in memory
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( canonical_to_legacy_truncates_threshold )
{
   authority auth;
   auth.set_weight_threshold(100000); // exceeds uint16_t max (65535)

   std::vector<char> pq_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   pq_public_key_type pq_key( 0, pq_key_data );
   auth.add_authority( pq_key, 100000 );

   auth.canonical_to_legacy();

   // PQ keys persist in memory through canonical_to_legacy
   BOOST_CHECK_EQUAL( auth.pq_key_auths.value.size(), 1 );

   // Threshold truncated to uint16_t max
   BOOST_CHECK_EQUAL( auth.weight_threshold_legacy, 65535u ); // UINT16_MAX
}

//------------------------------------------------------------------------------
// Test: mixed classical/address/PQ authority weight calculation
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( mixed_authority_weight_calculation )
{
   authority auth;
   auth.set_weight_threshold(100);

   // Classical key: 30
   auth.add_authority( public_key_type(), 30 );

   // Address: 20
   address addr;
   auth.address_auths[addr] = 20;

   // PQ key: 50
   std::vector<char> pq_key_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
   pq_public_key_type pq_key( 0, pq_key_data );
   auth.add_authority( pq_key, 50 );

   // Total: 30 + 20 + 50 = 100 >= threshold 100
   uint64_t total = 0;
   for( const auto& kv : auth.key_auths ) total += kv.second;
   for( const auto& kv : auth.address_auths ) total += kv.second;
   for( const auto& kv : auth.pq_key_auths.value ) total += kv.second;
   BOOST_CHECK_EQUAL( total, 100 );
   BOOST_CHECK_EQUAL( auth.num_auths(), 3 );
}

BOOST_AUTO_TEST_SUITE_END()
