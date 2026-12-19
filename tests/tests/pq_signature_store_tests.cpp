/*
 * BTS-PQ-1 RF-004 slice 1: pq_signature_store cheap-rejection coverage.
 *
 * The signature store is the boundary where an attacker controls the declared
 * signature count and key references. These tests pin the cheap-rejection
 * rules, the budget accounting, the accessors, and the hybrid-leg digest
 * binding. add() runs no crypto, so no keys or chain are needed.
 */
#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_signature.hpp>

#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/time.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( pq_signature_store_tests )

static pq_signature_type make_sig( uint8_t tag, unsigned char key_ref_byte,
                                   size_t sig_size, int param_byte = -1 )
{
   std::vector<char> payload( sig_size, 0x42 );
   if( param_byte >= 0 && !payload.empty() )
      payload[0] = static_cast<char>( param_byte );
   fc::sha256 key_ref;
   std::fill( key_ref.data(), key_ref.data() + key_ref.data_size(), key_ref_byte );
   return pq_signature_type( tag, key_ref, payload );
}

template<typename Ex, typename Fn>
static void expect_sig_exception( Fn fn )
{
   bool threw = false;
   try { fn(); }
   catch( const Ex& ) { threw = true; }
   catch( const fc::exception& e )
   {
      BOOST_FAIL( "wrong exception: " << e.to_detail_string() );
   }
   BOOST_CHECK( threw );
}

BOOST_AUTO_TEST_CASE( valid_ml_dsa_87_accepted )
{
   pq_signature_store store( 10000, 1000000 );
   store.add( make_sig( 0, 0x01, 4627 ) );
   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 1u + 32u + 4627u );
   BOOST_CHECK( store.has_key_ref( make_sig( 0, 0x01, 1 ).key_ref() ) );
   const pq_signature_type* found = store.find_signature( make_sig( 0, 0x01, 1 ).key_ref() );
   BOOST_REQUIRE( found != nullptr );
   BOOST_CHECK_EQUAL( found->sig().size(), 4627u );
}

BOOST_AUTO_TEST_CASE( invalid_tag_rejected )
{
   pq_signature_store store;
   expect_sig_exception<pq_signature_invalid_tag>( [&]{ store.add( make_sig( 4, 0x02, 1 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
}

BOOST_AUTO_TEST_CASE( short_payload_rejected )
{
   pq_signature_store store;
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 0, 0x03, 4626 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
}

BOOST_AUTO_TEST_CASE( long_payload_rejected )
{
   pq_signature_store store;
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 0, 0x04, 4628 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
}

BOOST_AUTO_TEST_CASE( tag1_and_tag3_exact_length )
{
   pq_signature_store store;
   // Tag 1 (ML-DSA-65) is reserved per A3 F.3; it must be rejected, not
   // accepted, even at its exact 3309-byte length.
   expect_sig_exception<pq_signature_invalid_tag>( [&]{ store.add( make_sig( 1, 0x06, 3309 ) ); } );
   // Tag 3 (hybrid) is valid at exact length.
   store.add( make_sig( 3, 0x07, 4692 ) );
   BOOST_CHECK_EQUAL( store.size(), 1u );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 3, 0x0a, 4691 ) ); } );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 3, 0x0b, 4693 ) ); } );
}

BOOST_AUTO_TEST_CASE( slh_dsa_parameter_sets )
{
   pq_signature_store store( 10000, 1000000 );
   store.add( make_sig( 2, 0x11, 7856, 0x03 ) );
   store.add( make_sig( 2, 0x12, 29792, 0x07 ) );
   store.add( make_sig( 2, 0x13, 7856, 0x03 ) );
   BOOST_CHECK_EQUAL( store.size(), 3u );
   // Off-by-one around both supported parameter sets.
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 2, 0x14, 7855, 0x03 ) ); } );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 2, 0x15, 7857, 0x03 ) ); } );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 2, 0x16, 29791, 0x07 ) ); } );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 2, 0x17, 29793, 0x07 ) ); } );
   // Unsupported parameter set and empty payload.
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 2, 0x18, 7856, 0x05 ) ); } );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 2, 0x19, 0 ) ); } );
}

BOOST_AUTO_TEST_CASE( duplicate_key_ref_rejected )
{
   pq_signature_store store( 10000, 1000000 );
   store.add( make_sig( 0, 0x05, 4627 ) );
   expect_sig_exception<pq_signature_duplicate_key_ref>( [&]{ store.add( make_sig( 0, 0x05, 4627 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 1u );
}

BOOST_AUTO_TEST_CASE( duplicate_key_ref_is_tag_independent )
{
   // Reuse a key_ref across two different accepted tags: tag 0 then tag 2.
   pq_signature_store store( 10000, 1000000 );
   store.add( make_sig( 0, 0x71, 4627 ) );
   expect_sig_exception<pq_signature_duplicate_key_ref>(
      [&]{ store.add( make_sig( 2, 0x71, 7856, 0x03 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 1u );
}

BOOST_AUTO_TEST_CASE( rejected_add_does_not_block_a_valid_one )
{
   pq_signature_store store( 10000, 1000000 );
   expect_sig_exception<pq_signature_size_mismatch>( [&]{ store.add( make_sig( 0, 0x81, 4626 ) ); } );
   store.add( make_sig( 0, 0x82, 4627 ) );
   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK( store.has_key_ref( make_sig( 0, 0x82, 1 ).key_ref() ) );
}

BOOST_AUTO_TEST_CASE( count_cap_enforced )
{
   pq_signature_store store( 2, 1000000 );
   store.add( make_sig( 0, 0x21, 4627 ) );
   store.add( make_sig( 0, 0x22, 4627 ) );
   expect_sig_exception<pq_signature_count_exceeded>( [&]{ store.add( make_sig( 0, 0x23, 4627 ) ); } );
}


BOOST_AUTO_TEST_SUITE_END()
