/*
 * BTS-PQ-1 RF-004: block serving format decision.
 *
 * A block must be served in the wire format it was produced in. The decision
 * is keyed by the PQ activation height recorded when the one-way
 * pq_serialization_active latch is promoted at maintenance, not by the
 * compile-time hardfork constant. These tests pin the height recording and the
 * per-block decision.
 */
#include <boost/test/unit_test.hpp>

#include <graphene/chain/block_database.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/utilities/tempdir.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/protocol/chain_parameters.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;
using namespace graphene::protocol;

BOOST_FIXTURE_TEST_SUITE( format_serving_tests, database_fixture )

BOOST_AUTO_TEST_CASE( default_chain_has_no_activation_height )
{
   chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_activation_block_num(), 0u );
   BOOST_CHECK_EQUAL( db.get_global_properties().parameters.get_pq_activation_block_num(), 0u );
   BOOST_CHECK_EQUAL( db.get_global_properties().pq_activation_height, 0u );
   BOOST_CHECK( db.serialization_format_for_block( db.head_block_num() ) == fc::raw::pq_format::legacy );
   BOOST_CHECK( db.serialization_format_for_block( 0 ) == fc::raw::pq_format::legacy );
}

BOOST_AUTO_TEST_CASE( activation_height_switches_the_format )
{
   const uint32_t activation = 100;
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = activation;
   });

   BOOST_CHECK_EQUAL( db.get_global_properties().pq_activation_height, activation );
   BOOST_CHECK( db.serialization_format_for_block( activation - 1 ) == fc::raw::pq_format::legacy );
   BOOST_CHECK( db.serialization_format_for_block( activation ) == fc::raw::pq_format::current );
   BOOST_CHECK( db.serialization_format_for_block( activation + 1 ) == fc::raw::pq_format::current );
}

BOOST_AUTO_TEST_CASE( activation_height_is_time_independent_no_moving_boundary )
{
   // GOV-4: with the activation height recorded, the format decision must not
   // depend on head_block_time. The old time-floor estimation marked blocks
   // current when the fork time passed even though they were produced before
   // activation, then reclassified them as legacy on restart.
   const uint32_t activation = 100;
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = activation;
   });

   // Before activation: legacy regardless of how far past the fork time we are.
   BOOST_CHECK( db.serialization_format_for_block( activation - 1 ) == fc::raw::pq_format::legacy );
   BOOST_CHECK( db.serialization_format_for_block( 0 ) == fc::raw::pq_format::legacy );
   // At and after activation: current, regardless of head_block_time.
   BOOST_CHECK( db.serialization_format_for_block( activation ) == fc::raw::pq_format::current );
   BOOST_CHECK( db.serialization_format_for_block( activation + 50 ) == fc::raw::pq_format::current );
}

BOOST_AUTO_TEST_CASE( maintenance_promotion_stamps_the_activation_height )
{
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      chain_parameters next = p.parameters;
      next.extensions.value.pq_serialization_active = true;
      p.pending_parameters = next;
   });

   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );

   const uint32_t maintenance_block = db.head_block_num();
   const global_property_object& gpo = db.get_global_properties();
   const uint32_t activation_block_num =
      gpo.parameters.get_pq_activation_block_num();
   const uint32_t activation_height = gpo.pq_activation_height;
   BOOST_REQUIRE( activation_block_num != 0 );
   BOOST_REQUIRE( activation_height != 0 );
   BOOST_CHECK_EQUAL( activation_block_num, activation_height );

   // The block that promoted the latch was produced and stored under legacy, so
   // the activation height is the block after it.
   BOOST_CHECK_EQUAL( activation_height, maintenance_block + 1 );
   BOOST_CHECK( db.serialization_format_for_block( maintenance_block ) == fc::raw::pq_format::legacy );
   BOOST_CHECK( db.serialization_format_for_block( activation_height ) == fc::raw::pq_format::current );

   // The maintenance block must still round-trip: its stored bytes are legacy
   // even though chain state now says the next block is current.
   optional<signed_block> fetched = db.fetch_block_by_number( maintenance_block );
   BOOST_REQUIRE( fetched.valid() );
   BOOST_CHECK( fetched->id() == db.get_block_id_for_num( maintenance_block ) );
}

BOOST_AUTO_TEST_CASE( post_activation_block_survives_storage_round_trip )
{
   // The next generated block is the first current-format block. It carries a
   // state anchor, which is a pq_gated field. Storage must pack it under the
   // block's own format and fetch must unpack the same way, or the anchor is
   // silently dropped and the recomputed id differs from the stored id.
   const uint32_t activation = db.head_block_num() + 1;
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = activation;
   });

   signed_block generated = generate_block();
   BOOST_CHECK_EQUAL( generated.block_num(), activation );
   BOOST_CHECK( generated.state_anchor.value != fc::sha256() );

   optional<signed_block> fetched = db.fetch_block_by_number( generated.block_num() );
   BOOST_REQUIRE( fetched.valid() );
   BOOST_CHECK( fetched->state_anchor.value == generated.state_anchor.value );
   BOOST_CHECK( fetched->id() == generated.id() );
}

BOOST_AUTO_TEST_CASE( block_database_uses_the_format_provider )
{
   // Direct block_database reads (reindex, open, last()) bypass the database
   // wrappers. The provider must make them pack and unpack in the block's own
   // format; otherwise the last-index-entry corruption check truncates the
   // index after activation.
   fc::temp_directory data_dir( graphene::utilities::temp_directory_path() );
   block_database bdb;
   bdb.open( data_dir.path() / "blocks" );
   bdb.set_format_provider( []( uint32_t ) { return fc::raw::pq_format::current; } );

   signed_block block;
   block.timestamp = fc::time_point_sec( 1600000000 );
   block.state_anchor.value = fc::sha256::hash( "anchor", 6 );
   block.witness_pq_signature.value =
      pq_signature_type( 0, fc::sha256(), std::vector<char>( 4627, 0x42 ) );
   block.transaction_merkle_root = fc::ripemd160::hash( "merkle", 6 );

   block_id_type id;
   {
      fc::raw::scoped_pq_format current( fc::raw::pq_format::current );
      id = block.id();
   }
   bdb.store( id, block );
   bdb.flush();

   optional<signed_block> fetched = bdb.fetch_by_number( block_header::num_from_id( id ) );
   BOOST_REQUIRE( fetched.valid() );
   BOOST_CHECK( fetched->state_anchor.value == block.state_anchor.value );

   optional<signed_block> last = bdb.last();
   BOOST_REQUIRE( last.valid() );
   fc::raw::scoped_pq_format current_id_scope( fc::raw::pq_format::current );
   BOOST_CHECK( last->id() == id );
   bdb.close();
}

BOOST_AUTO_TEST_CASE( empty_witness_pq_signature_round_trips )
{
   // A witness without a PQ signing key produces an empty witness_pq_signature.
   // Under current format this must pack as absent-tag (0xFF) with no sig bytes
   // and unpack back to the same empty state, so block storage does not abort.
   signed_block_header header;
   header.timestamp = fc::time_point_sec( 1600000000 );
   header.witness = witness_id_type( 1 );
   header.state_anchor.value = fc::sha256::hash( "anchor", 6 );

   fc::raw::scoped_pq_format current( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( header );
   auto back = fc::raw::unpack< signed_block_header >( packed );
   BOOST_CHECK( back.witness_pq_signature.value.sig().empty() );
   BOOST_CHECK_EQUAL( back.witness_pq_signature.value.which(),
                      fc::raw::PQ_SIGNATURE_ABSENT_TAG );
   BOOST_CHECK_EQUAL( back.state_anchor.value, header.state_anchor.value );
}

BOOST_AUTO_TEST_SUITE_END()