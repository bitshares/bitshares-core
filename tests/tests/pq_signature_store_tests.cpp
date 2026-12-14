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
#include <fc/time.hpp>

#include <algorithm>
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
   pq_signature_store store;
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

BOOST_AUTO_TEST_CASE( over_length_rejected )
{
   pq_signature_store store;
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 0, 0x03, 4626 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
}

BOOST_AUTO_TEST_CASE( under_length_rejected )
{
   pq_signature_store store;
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 0, 0x04, 4628 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
}

BOOST_AUTO_TEST_CASE( slh_dsa_parameter_sets )
{
   pq_signature_store store;
   store.add( make_sig( 2, 0x11, 7856, 0x03 ) );
   store.add( make_sig( 2, 0x12, 29792, 0x07 ) );
   BOOST_CHECK_EQUAL( store.size(), 2u );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x13, 7856, 0x05 ) ); } );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x14, 0 ) ); } );
}

BOOST_AUTO_TEST_CASE( duplicate_key_ref_rejected )
{
   pq_signature_store store;
   store.add( make_sig( 0, 0x05, 4627 ) );
   expect_sig_exception<pq_signature_duplicate_key_ref>( [&]{ store.add( make_sig( 0, 0x05, 4627 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 1u );
}

BOOST_AUTO_TEST_CASE( count_cap_enforced )
{
   pq_signature_store store( 2, 1000000 );
   store.add( make_sig( 0, 0x21, 4627 ) );
   store.add( make_sig( 0, 0x22, 4627 ) );
   expect_sig_exception<pq_signature_count_exceeded>( [&]{ store.add( make_sig( 0, 0x23, 4627 ) ); } );
}

BOOST_AUTO_TEST_CASE( byte_budget_enforced )
{
   pq_signature_store store( 10, 100 );
   expect_sig_exception<pq_signature_byte_budget_exceeded>( [&]{ store.add( make_sig( 0, 0x31, 4627 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 0u );
}

BOOST_AUTO_TEST_CASE( accessors_stable )
{
   pq_signature_store store;
   store.add( make_sig( 0, 0x41, 4627 ) );
   store.add( make_sig( 1, 0x42, 3309 ) );
   store.add( make_sig( 3, 0x43, 4692 ) );
   BOOST_CHECK_EQUAL( store.size(), 3u );
   BOOST_CHECK_EQUAL( store.key_refs().size(), 3u );
   BOOST_CHECK_EQUAL( store.signatures().size(), 3u );
   BOOST_CHECK( store.find_signature( make_sig( 1, 0x42, 1 ).key_ref() ) != nullptr );
   BOOST_CHECK( store.find_signature( make_sig( 1, 0x44, 1 ).key_ref() ) == nullptr );
}

BOOST_AUTO_TEST_CASE( ten_thousand_rejected_cheaply )
{
   pq_signature_store store( 20000, 1000000000 );
   store.add( make_sig( 0, 0x51, 4627 ) );

   auto start = fc::time_point::now();
   for( int i = 0; i < 50000; ++i )
      expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 0, 0x52, 4626 ) ); } );
   auto elapsed = fc::time_point::now() - start;

   BOOST_CHECK_EQUAL( store.size(), 1u );        // no accepted growth
   BOOST_CHECK( elapsed.count() < 1000000 );     // under one second in microseconds
}

BOOST_AUTO_TEST_CASE( hybrid_leg_digest_binding )
{
   fc::sha384 chain_id; std::fill( chain_id.data(), chain_id.data() + chain_id.data_size(), 0x61 );
   fc::sha384 tx_digest; std::fill( tx_digest.data(), tx_digest.data() + tx_digest.data_size(), 0x62 );
   fc::sha384 key_ref; std::fill( key_ref.data(), key_ref.data() + key_ref.data_size(), 0x63 );
   std::vector<char> classical( 65, 0x64 );

   auto base = pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, classical, key_ref );
   auto again = pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, classical, key_ref );
   BOOST_CHECK( base == again );

   auto flipped = classical; flipped[0] = static_cast<char>( flipped[0] ^ 0x01 );
   BOOST_CHECK( base != pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, flipped, key_ref ) );

   auto other_key = key_ref; other_key.data()[0] = static_cast<unsigned char>( other_key.data()[0] ^ 0x01 );
   BOOST_CHECK( base != pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, classical, other_key ) );

   auto other_tx = tx_digest; other_tx.data()[0] = static_cast<unsigned char>( other_tx.data()[0] ^ 0x01 );
   BOOST_CHECK( base != pq_signature_store::hybrid_leg_digest( chain_id, other_tx, classical, key_ref ) );
}

BOOST_AUTO_TEST_SUITE_END()
