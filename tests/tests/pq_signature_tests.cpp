#include <boost/test/unit_test.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/io/raw.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/transaction.hpp>

BOOST_AUTO_TEST_SUITE( pq_signature_tests )

BOOST_AUTO_TEST_CASE( legacy_signature_is_65_bytes )
{
   graphene::protocol::signature_type s;
   BOOST_CHECK_EQUAL( fc::raw::pack_size( s ), 65u );
}

BOOST_AUTO_TEST_CASE( pq_signature_wire_size_is_tag_plus_keyref_plus_sig )
{
   graphene::protocol::pq_signature_type s;
   s._tag = 0;
   s._key_ref = fc::sha256::hash( "k" );
   s._sig.assign( 4627, 0 );
   BOOST_CHECK_EQUAL( fc::raw::pack_size( s ), 1u + 32u + 4627u );
}

BOOST_AUTO_TEST_CASE( legacy_transaction_bytes_ignore_pq_signatures )
{
   graphene::protocol::signed_transaction a, b;
   b.pq_signatures.value.emplace_back();
   fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
   BOOST_CHECK_EQUAL( fc::raw::pack_size( a ), fc::raw::pack_size( b ) );
}

BOOST_AUTO_TEST_CASE( pq_signature_current_format_adds_bytes )
{
   graphene::protocol::signed_transaction a, b;
   b.pq_signatures.value.emplace_back();
   fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
   BOOST_CHECK( fc::raw::pack_size( b ) > fc::raw::pack_size( a ) );
}

BOOST_AUTO_TEST_CASE( pq_signature_pack_round_trip )
{
   graphene::protocol::pq_signature_type orig;
   orig._tag = 0;
   orig._key_ref = fc::sha256::hash( "test-key" );
   orig._sig.assign( 4627, 0x42 );

   auto packed = fc::raw::pack( orig );
   auto unpacked = fc::raw::unpack< graphene::protocol::pq_signature_type >( packed );

   BOOST_CHECK( orig == unpacked );
   BOOST_CHECK_EQUAL( unpacked.which(), 0u );
   BOOST_CHECK_EQUAL( unpacked.key_ref(), orig.key_ref() );
   BOOST_CHECK_EQUAL( unpacked.sig().size(), 4627u );
}

BOOST_AUTO_TEST_CASE( pq_signed_transaction_fits_within_pq_cap )
{
   // A full PQ-signed transaction (several ML-DSA-87 signatures, 4,627 B each)
   // must fit within the PQ-appropriate default cap of 1 MiB (config.hpp).
   graphene::protocol::signed_transaction trx;
   for( int i = 0; i < 4; ++i )
   {
      graphene::protocol::pq_signature_type sig;
      sig._tag = 0; // ML-DSA-87
      sig._key_ref = fc::sha256::hash( "k" );
      sig._sig.assign( 4627, 0x42 );
      trx.pq_signatures.value.emplace_back( sig );
   }
   fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( trx );
   BOOST_CHECK_LE( packed.size(), (size_t)(1u << 20) );
}

BOOST_AUTO_TEST_CASE( pq_signed_transaction_exceeds_legacy_cap )
{
   // The legacy 2048-byte cap cannot carry even a small PQ-signed transaction,
   // which is why the default was raised to 1 MiB.
   graphene::protocol::signed_transaction trx;
   for( int i = 0; i < 4; ++i )
   {
      graphene::protocol::pq_signature_type sig;
      sig._tag = 0; // ML-DSA-87
      sig._key_ref = fc::sha256::hash( "k" );
      sig._sig.assign( 4627, 0x42 );
      trx.pq_signatures.value.emplace_back( sig );
   }
   fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( trx );
   BOOST_CHECK_GT( packed.size(), (size_t)2048 );
}

BOOST_AUTO_TEST_SUITE_END()
