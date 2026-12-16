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
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 0, 0x03, 4626 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
}

BOOST_AUTO_TEST_CASE( long_payload_rejected )
{
   pq_signature_store store;
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 0, 0x04, 4628 ) ); } );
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
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 3, 0x0a, 4691 ) ); } );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 3, 0x0b, 4693 ) ); } );
}

BOOST_AUTO_TEST_CASE( slh_dsa_parameter_sets )
{
   pq_signature_store store( 10000, 1000000 );
   store.add( make_sig( 2, 0x11, 7856, 0x03 ) );
   store.add( make_sig( 2, 0x12, 29792, 0x07 ) );
   store.add( make_sig( 2, 0x13, 7856, 0x03 ) );
   BOOST_CHECK_EQUAL( store.size(), 3u );
   // Off-by-one around both supported parameter sets.
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x14, 7855, 0x03 ) ); } );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x15, 7857, 0x03 ) ); } );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x16, 29791, 0x07 ) ); } );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x17, 29793, 0x07 ) ); } );
   // Unsupported parameter set and empty payload.
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x18, 7856, 0x05 ) ); } );
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 2, 0x19, 0 ) ); } );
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
   expect_sig_exception<pq_signature_over_length>( [&]{ store.add( make_sig( 0, 0x81, 4626 ) ); } );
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

BOOST_AUTO_TEST_CASE( byte_budget_enforced )
{
   pq_signature_store store( 10, 100 );
   expect_sig_exception<pq_signature_byte_budget_exceeded>( [&]{ store.add( make_sig( 0, 0x31, 4627 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 0u );
}

BOOST_AUTO_TEST_CASE( byte_budget_equality_is_accepted )
{
   // One tag-0 envelope is exactly 1 + 32 + 4627 bytes. A budget equal to that
   // value must accept it (the cap is exclusive: only growth past it rejects),
   // and the next envelope must reject.
   const uint64_t one_sig = 1u + 32u + 4627u;
   pq_signature_store store( 10, one_sig );
   store.add( make_sig( 0, 0x32, 4627 ) );
   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK_EQUAL( store.total_bytes(), one_sig );
   expect_sig_exception<pq_signature_byte_budget_exceeded>( [&]{ store.add( make_sig( 0, 0x33, 4627 ) ); } );
}

BOOST_AUTO_TEST_CASE( zero_byte_budget_rejects_all )
{
   // A zero maximum_signature_data_size means no PQ signature bytes are
   // allowed (the chain param is unset/zero). Only an explicit non-zero
   // budget permits PQ signatures.
   pq_signature_store store( 10000, 0 );
   expect_sig_exception<pq_signature_byte_budget_exceeded>( [&]{ store.add( make_sig( 0, 0x91, 4627 ) ); } );
   expect_sig_exception<pq_signature_byte_budget_exceeded>( [&]{ store.add( make_sig( 3, 0x92, 4692 ) ); } );
   BOOST_CHECK_EQUAL( store.size(), 0u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 0u );
}

BOOST_AUTO_TEST_CASE( accessors_stable )
{
   pq_signature_store store( 10000, 1000000 );
   store.add( make_sig( 0, 0x41, 4627 ) );
   store.add( make_sig( 2, 0x42, 7856, 0x03 ) );
   store.add( make_sig( 3, 0x43, 4692 ) );
   BOOST_CHECK_EQUAL( store.size(), 3u );
   BOOST_CHECK_EQUAL( store.key_refs().size(), 3u );
   BOOST_CHECK_EQUAL( store.signatures().size(), 3u );
   BOOST_CHECK( store.find_signature( make_sig( 2, 0x42, 1 ).key_ref() ) != nullptr );
   BOOST_CHECK( store.find_signature( make_sig( 2, 0x44, 1 ).key_ref() ) == nullptr );
}

BOOST_AUTO_TEST_CASE( mass_rejection_leaves_store_unchanged )
{
   pq_signature_store store( 20000, 1000000000 );
   store.add( make_sig( 0, 0x51, 4627 ) );
   const uint64_t bytes_after_valid = store.total_bytes();

   const pq_signature_type bad = make_sig( 0, 0x52, 4626 );
   auto start = fc::time_point::now();
   for( int i = 0; i < 20000; ++i )
      expect_sig_exception<pq_signature_over_length>( [&]{ store.add( bad ); } );
   auto elapsed = fc::time_point::now() - start;

   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK_EQUAL( store.total_bytes(), bytes_after_valid );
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

   auto other_chain = chain_id; other_chain.data()[0] = static_cast<unsigned char>( other_chain.data()[0] ^ 0x01 );
   BOOST_CHECK( base != pq_signature_store::hybrid_leg_digest( other_chain, tx_digest, classical, key_ref ) );

   // Empty classical signature must hash and must differ from a non-empty one.
   std::vector<char> empty;
   auto empty_digest = pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, empty, key_ref );
   BOOST_CHECK( empty_digest != base );
}

BOOST_AUTO_TEST_CASE( hybrid_leg_digest_known_answer )
{
   // Independent recomputation of the documented layout:
   // SHA-384("BTS-PQ-HYBRID/v1" || chain_id || tx_digest || classical_sig || key_ref)
   const std::string domain = "BTS-PQ-HYBRID/v1";
   fc::sha384 chain_id; std::fill( chain_id.data(), chain_id.data() + chain_id.data_size(), 0x71 );
   fc::sha384 tx_digest; std::fill( tx_digest.data(), tx_digest.data() + tx_digest.data_size(), 0x72 );
   fc::sha384 key_ref; std::fill( key_ref.data(), key_ref.data() + key_ref.data_size(), 0x73 );
   std::vector<char> classical( 65, 0x74 );

   std::vector<char> input( domain.begin(), domain.end() );
   input.insert( input.end(), reinterpret_cast<const char*>( chain_id.data() ),
                 reinterpret_cast<const char*>( chain_id.data() ) + chain_id.data_size() );
   input.insert( input.end(), reinterpret_cast<const char*>( tx_digest.data() ),
                 reinterpret_cast<const char*>( tx_digest.data() ) + tx_digest.data_size() );
   input.insert( input.end(), classical.begin(), classical.end() );
   input.insert( input.end(), reinterpret_cast<const char*>( key_ref.data() ),
                 reinterpret_cast<const char*>( key_ref.data() ) + key_ref.data_size() );

   const fc::sha384 expected = fc::sha384::hash( input.data(), static_cast<uint32_t>( input.size() ) );
   auto actual = pq_signature_store::hybrid_leg_digest( chain_id, tx_digest, classical, key_ref );
   std::array<unsigned char, 48> expected_bytes{};
   std::copy( expected.data(), expected.data() + expected.data_size(), expected_bytes.begin() );
   BOOST_CHECK( actual == expected_bytes );
}

BOOST_AUTO_TEST_CASE( empty_signature_round_trip )
{
   // An absent signature encodes as absent-tag (0xFF) with no signature bytes.
   fc::sha256 key_ref; std::fill( key_ref.data(), key_ref.data() + key_ref.data_size(), 0x99 );
   pq_signature_type absent( fc::raw::PQ_SIGNATURE_ABSENT_TAG, key_ref, {} );
   BOOST_CHECK( absent.sig().empty() );

   pq_signature_store store( 10000, 1000000 );
   store.add( absent );
   BOOST_CHECK_EQUAL( store.size(), 1u );
   BOOST_CHECK_EQUAL( store.total_bytes(), 1u + 32u );   // tag + key_ref, no sig

   const pq_signature_type* found = store.find_signature( key_ref );
   BOOST_REQUIRE( found != nullptr );
   BOOST_CHECK( found->sig().empty() );
   BOOST_CHECK_EQUAL( found->which(), fc::raw::PQ_SIGNATURE_ABSENT_TAG );
}

BOOST_AUTO_TEST_CASE( empty_signature_unpacks_from_current_wire )
{
   // Round-trip an absent signature through pack/unpack under current format.
   fc::sha256 key_ref; std::fill( key_ref.data(), key_ref.data() + key_ref.data_size(), 0xaa );
   pq_signature_type absent( fc::raw::PQ_SIGNATURE_ABSENT_TAG, key_ref, {} );
   auto packed = fc::raw::pack( absent );
   auto back = fc::raw::unpack< pq_signature_type >( packed );
   BOOST_CHECK_EQUAL( back.which(), fc::raw::PQ_SIGNATURE_ABSENT_TAG );
   BOOST_CHECK_EQUAL( back.key_ref(), key_ref );
}

BOOST_AUTO_TEST_SUITE_END()
