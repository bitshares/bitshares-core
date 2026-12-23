/*
 * BTS-PQ-1 BSIP-137 S-1: pq_public_key_type base58 forms.
 *
 * One prefix per tag, longest prefix matched first, SHA-384-truncated
 * checksum, and exact payload size enforced on decode.
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/crypto/base58.hpp>

using namespace graphene::protocol;

namespace {

std::string encode_raw( const std::string& prefix, uint8_t tag,
                        const std::vector<char>& data )
{
   std::vector<char> buf;
   buf.push_back( static_cast<char>( tag ) );
   buf.insert( buf.end(), data.begin(), data.end() );
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   buf.insert( buf.end(), h.data(), h.data() + 4 );
   return prefix + fc::to_base58( buf );
}

} // namespace

BOOST_AUTO_TEST_SUITE( pq_key_string_tests )

BOOST_AUTO_TEST_CASE( pq_key_mldsa87_prefix_and_round_trip )
{
   std::vector<char> data( 2592, 0x42 );
   pq_public_key_type key( 0, data );
   std::string s = key.to_string();
   BOOST_CHECK_EQUAL( s.substr( 0, 6 ), "BTSMLD" );
   BOOST_CHECK( s.substr( 0, 8 ) != "BTSMLD65" );

   pq_public_key_type back = pq_public_key_type::from_string( s );
   BOOST_CHECK_EQUAL( back.which(), 0 );
   BOOST_CHECK( back.data() == data );
}

BOOST_AUTO_TEST_CASE( pq_key_commitment_prefix_and_round_trip )
{
   std::vector<char> data( 32, 0x07 );
   pq_public_key_type key( 3, data );
   std::string s = key.to_string();
   BOOST_CHECK_EQUAL( s.substr( 0, 6 ), "BTSCOM" );

   pq_public_key_type back = pq_public_key_type::from_string( s );
   BOOST_CHECK_EQUAL( back.which(), 3 );
   BOOST_CHECK( back.data() == data );
}

BOOST_AUTO_TEST_CASE( pq_key_slhdsa_prefix_and_round_trip )
{
   std::vector<char> data;
   data.push_back( 0x03 );                       // SLH-DSA-128s parameter set (I4)
   data.insert( data.end(), 32, 0x11 );
   pq_public_key_type key( 2, data );
   std::string s = key.to_string();
   BOOST_CHECK_EQUAL( s.substr( 0, 6 ), "BTSLHS" );

   pq_public_key_type back = pq_public_key_type::from_string( s );
   BOOST_CHECK_EQUAL( back.which(), 2 );
   BOOST_CHECK( back.data() == data );
}

BOOST_AUTO_TEST_CASE( pq_key_slhdsa_256s_prefix_and_round_trip )
{
   std::vector<char> data;
   data.push_back( 0x07 );                       // SLH-DSA-256s parameter set (I4)
   data.insert( data.end(), 64, 0x22 );
   pq_public_key_type key( 2, data );
   std::string s = key.to_string();
   BOOST_CHECK_EQUAL( s.substr( 0, 6 ), "BTSLHS" );

   pq_public_key_type back = pq_public_key_type::from_string( s );
   BOOST_CHECK_EQUAL( back.which(), 2 );
   BOOST_CHECK( back.data() == data );
}

BOOST_AUTO_TEST_CASE( pq_key_slhdsa_non_normative_pset_rejected )
{
   // I4 retires 0x00/0x01: the only valid SLH-DSA parameter-set bytes are
   // 0x03 (128s) and 0x07 (256s). Both encode and decode must reject them.
   for( uint8_t bad_pset : { 0x00, 0x01, 0x02 } )
   {
      std::vector<char> data;
      data.push_back( static_cast<char>( bad_pset ) );
      data.insert( data.end(), 32, 0x11 );

      pq_public_key_type key( 2, data );
      BOOST_CHECK_THROW( key.to_string(), fc::exception );

      // Decode path: bypass to_string() with a raw base58 body.
      std::string s = encode_raw( "BTSLHS", 2, data );
      BOOST_CHECK_THROW( pq_public_key_type::from_string( s ), fc::exception );
   }
}

BOOST_AUTO_TEST_CASE( pq_key_mldsa65_prefix_is_not_confused_with_mldsa87 )
{
   // Tag 1 is reserved and has its own prefix. Decoding must see tag 1, not 0.
   std::vector<char> data( 1952, 0x33 );
   std::string s = encode_raw( "BTSMLD65", 1, data );
   pq_public_key_type back = pq_public_key_type::from_string( s );
   BOOST_CHECK_EQUAL( back.which(), 1 );
   BOOST_CHECK( back.data() == data );
}

BOOST_AUTO_TEST_CASE( pq_key_prefix_tag_mismatch_rejected )
{
   // A well-formed BTSMLD65 body relabelled as BTSMLD must be rejected.
   std::vector<char> data( 1952, 0x33 );
   std::string mislabelled = encode_raw( "BTSMLD", 1, data );
   BOOST_CHECK_THROW( pq_public_key_type::from_string( mislabelled ), fc::exception );
}

BOOST_AUTO_TEST_CASE( pq_key_wrong_length_rejected )
{
   // Tag 0 requires 2592 bytes; a short payload must not decode.
   std::vector<char> data( 33, 0x01 );
   std::string s = encode_raw( "BTSMLD", 0, data );
   BOOST_CHECK_THROW( pq_public_key_type::from_string( s ), fc::exception );
}

BOOST_AUTO_TEST_CASE( pq_key_bad_checksum_rejected )
{
   std::vector<char> data( 2592, 0x42 );
   std::string s = pq_public_key_type( 0, data ).to_string();
   s.back() = ( s.back() == '1' ? '2' : '1' );
   BOOST_CHECK_THROW( pq_public_key_type::from_string( s ), fc::exception );
}

BOOST_AUTO_TEST_CASE( pq_key_unknown_prefix_rejected )
{
   std::vector<char> data( 32, 0x07 );
   std::string s = encode_raw( "BTSXYZ", 3, data );
   BOOST_CHECK_THROW( pq_public_key_type::from_string( s ), fc::exception );
}

BOOST_AUTO_TEST_CASE( pq_key_key_id_is_tag_then_data )
{
   std::vector<char> data( 32, 0x07 );
   pq_public_key_type key( 3, data );
   std::vector<char> buf;
   buf.push_back( 3 );
   buf.insert( buf.end(), data.begin(), data.end() );
   // Spec F.1 / BSIP-151 / PV-09: key_id = SHA-384(tag || data)[:32]
   fc::sha384 full = fc::sha384::hash( buf.data(), buf.size() );
   fc::sha256 expected;
   memcpy( expected.data(), full.data(), 32 );
   BOOST_CHECK( key.key_id() == expected );
}

BOOST_AUTO_TEST_SUITE_END()
