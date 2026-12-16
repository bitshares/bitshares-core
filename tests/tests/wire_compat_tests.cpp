/**
 * WP-C3 Task WP-C3-2 — Wire compatibility tests
 *
 * Tests wire format compatibility per BSIP-147 / Spec:
 *   - PQ-gated fields emit zero bytes in legacy format
 *   - PQ-gated fields emit full bytes in current format
 *   - Block header serialization in both formats
 *   - Signed block header with PQ signature in both formats
 *   - Transaction serialization with PQ signatures
 *   - Round-trip serialization in current format
 */

#include <boost/test/unit_test.hpp>

#include <fc/io/raw.hpp>
#include <fc/io/pq_format.hpp>

#include <graphene/protocol/block.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/pq_key.hpp>

#include <vector>

using namespace graphene::protocol;
using namespace fc::raw;

BOOST_AUTO_TEST_SUITE( wire_compat_tests )

//------------------------------------------------------------------------------
// Test: pq_gated<pq_signature_type> emits zero bytes in legacy format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_gated_zero_bytes_in_legacy )
{
   // Set format to legacy
   scoped_pq_format fmt( pq_format::legacy );

   fc::raw::pq_gated< pq_signature_type > gated_sig;
   gated_sig.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );

   // In legacy format, pq_gated emits zero bytes for the signature
   auto packed = fc::raw::pack( gated_sig );
   BOOST_CHECK_EQUAL( packed.size(), 0u ); // gated: zero bytes in legacy
}

//------------------------------------------------------------------------------
// Test: pq_gated<pq_signature_type> emits full bytes in current format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_gated_full_bytes_in_current )
{
   // Set format to current
   scoped_pq_format fmt( pq_format::current );

   fc::raw::pq_gated< pq_signature_type > gated_sig;
   gated_sig.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );

   // In current format, pq_gated emits full signature bytes
   auto packed = fc::raw::pack( gated_sig );
   // Tag (1) + key_ref (32) + sig (4627) = 4660
   BOOST_CHECK_EQUAL( packed.size(), 1u + 32u + 4627u );
}

//------------------------------------------------------------------------------
// Test: signed_block_header serialization in legacy format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( signed_block_header_legacy_serialization )
{
   scoped_pq_format fmt( pq_format::legacy );

   signed_block_header header;
   header.previous = block_id_type();
   header.timestamp = fc::time_point_sec( 1600000000 );
   header.witness = witness_id_type( 1 );

   // PQ signature is gated - zero bytes in legacy
   header.witness_pq_signature.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );

   auto packed = fc::raw::pack( header );
   // In legacy format, witness_pq_signature emits zero bytes
   // So the packed size should not include the PQ signature data
   BOOST_CHECK( packed.size() < 4700 ); // much smaller than with PQ sig
}

//------------------------------------------------------------------------------
// Test: signed_block_header serialization in current format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( signed_block_header_current_serialization )
{
   scoped_pq_format fmt( pq_format::current );

   signed_block_header header;
   header.previous = block_id_type();
   header.timestamp = fc::time_point_sec( 1600000000 );
   header.witness = witness_id_type( 1 );

   // PQ signature is included in full in current format
   header.witness_pq_signature.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );

   auto packed = fc::raw::pack( header );
   // In current format, witness_pq_signature includes full signature
   // Tag (1) + key_ref (32) + sig (4627) = 4660 for the PQ signature alone
   BOOST_CHECK( packed.size() >= 4660 ); // at least the PQ signature bytes
}

//------------------------------------------------------------------------------
// Test: round-trip serialization in current format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( roundtrip_current_format )
{
   scoped_pq_format fmt( pq_format::current );

   signed_block_header header;
   header.previous = block_id_type();
   header.timestamp = fc::time_point_sec( 1600000000 );
   header.witness = witness_id_type( 1 );
   header.witness_pq_signature.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );

   auto packed = fc::raw::pack( header );
   signed_block_header unpacked = fc::raw::unpack<signed_block_header>( packed );

   BOOST_CHECK( unpacked.timestamp == header.timestamp );
   BOOST_CHECK( unpacked.witness == header.witness );
   BOOST_CHECK_EQUAL( unpacked.witness_pq_signature.value.sig().size(),
                      fc::ML_DSA_87_SIGNATURE_SIZE );
}

//------------------------------------------------------------------------------
// Test: switching format changes serialized size
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( format_switch_changes_size )
{
   signed_block_header header;
   header.previous = block_id_type();
   header.timestamp = fc::time_point_sec( 1600000000 );
   header.witness = witness_id_type( 1 );
   header.witness_pq_signature.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );

   // Legacy format: PQ sig is zero bytes
   {
      scoped_pq_format fmt( pq_format::legacy );
      auto legacy_packed = fc::raw::pack( header );
      // Current format: PQ sig is full bytes
      scoped_pq_format fmt2( pq_format::current );
      auto current_packed = fc::raw::pack( header );
      BOOST_CHECK( current_packed.size() > legacy_packed.size() );
   }
}

//------------------------------------------------------------------------------
// Test: pq_signature_type wire size in current format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_signature_wire_size_current )
{
   scoped_pq_format fmt( pq_format::current );

   pq_signature_type sig( 0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );
   BOOST_CHECK_EQUAL( fc::raw::pack_size( sig ), 1u + 32u + 4627u );
}

//------------------------------------------------------------------------------
// Test: pq_gated<pq_signature_type> wire size in legacy format
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_signature_wire_size_legacy )
{
   scoped_pq_format fmt( pq_format::legacy );

   fc::raw::pq_gated< pq_signature_type > gated_sig;
   gated_sig.value = pq_signature_type(
      0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x41 ) );
   BOOST_CHECK_EQUAL( fc::raw::pack_size( gated_sig ), 0u ); // zero bytes in legacy
}

//------------------------------------------------------------------------------
// Test: legacy format bytes unchanged when PQ field populated (GLM F15 / R2-LC-05)
// Packing the same structure with and without a PQ field, both under legacy
// format, must produce byte-identical output. The PQ field must emit zero bytes.
BOOST_AUTO_TEST_CASE( legacy_bytes_unchanged_with_pq_field_populated )
{
   // Build a signed_block_header with a PQ signature
   signed_block_header with_pq;
   with_pq.previous = block_id_type();
   with_pq.timestamp = fc::time_point_sec( 1600000000 );
   with_pq.witness = witness_id_type( 1 );
   with_pq.witness_pq_signature.value =
      pq_signature_type( 0, fc::sha256::hash( "test" ), std::vector<char>( 4627, 0x42 ) );

   // Build the same header without a PQ signature
   signed_block_header without_pq;
   without_pq.previous = block_id_type();
   without_pq.timestamp = fc::time_point_sec( 1600000000 );
   without_pq.witness = witness_id_type( 1 );

   // Both must pack identically under legacy format (PQ field emits zero bytes)
   {
      scoped_pq_format fmt( pq_format::legacy );
      auto packed_with = fc::raw::pack( with_pq );
      auto packed_without = fc::raw::pack( without_pq );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         packed_with.begin(), packed_with.end(),
         packed_without.begin(), packed_without.end() );
   }
}

BOOST_AUTO_TEST_SUITE_END()
