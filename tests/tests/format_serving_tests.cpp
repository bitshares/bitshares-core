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
#include <graphene/chain/witness_object.hpp>
#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/app/database_api.hpp>
#include <fc/io/json.hpp>
#include <fc/crypto/mldsa.hpp>
#include <cstring>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;
using namespace graphene::protocol;

//------------------------------------------------------------------------------
// Helper: register a PQ signing key on all witnesses so that block production
// succeeds once PQ serialization is active (GOV-9 enforcement).
//------------------------------------------------------------------------------
static void register_all_witness_pq_keys( database& db, const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   auto pq_sk = fc::mldsa87_private_key::from_seed( seed_arr );
   fc::mldsa87_public_key pk = pq_sk.public_key();
   pq_public_key_type pq_key( 0, pk.data() );

   const auto& witness_idx = db.get_index_type< witness_index >().indices().get< by_id >();
   for( const auto& w : witness_idx )
   {
      db.modify( w, [&]( witness_object& wo ) {
         wo.pq_signing_key = pq_key;
      } );
   }
}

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

   register_all_witness_pq_keys( db, "post-activation-witness-pq" );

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

//------------------------------------------------------------------------------
// GOV-13: API packing sites preserve PQ-gated fields under current format
// and emit zero bytes under legacy format.
//------------------------------------------------------------------------------

static pq_public_key_type make_gov13_pq_key( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   auto sk = fc::mldsa87_private_key::from_seed( seed_arr );
   fc::mldsa87_public_key pk = sk.public_key();
   return pq_public_key_type( 0, pk.data() );
}

// Create a PQ-only account and return its id. Leaves PQ serialization
// inactive (pre-activation state).
static account_id_type create_gov13_pq_account( database_fixture& f,
                                                 const std::string& name )
{
   auto pq_key = make_gov13_pq_key( name );
   authority auth;
   auth.weight_threshold = 50;
   auth.pq_key_auths.value[ pq_key ] = 50;

   account_create_operation op;
   op.registrar = GRAPHENE_TEMP_ACCOUNT;
   op.name = name;
   op.owner = auth;
   op.active = auth;
   op.options.memo_key = public_key_type();

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.expiration = f.db.head_block_time() + fc::seconds( 60 );
   trx.validate();
   f.db.push_transaction( trx, database::skip_nothing );
   f.generate_block();

   const auto& idx = f.db.get_index_type< account_index >().indices().get< by_name >();
   auto itr = idx.find( name );
   BOOST_REQUIRE( itr != idx.end() );
   return itr->get_id();
}

BOOST_AUTO_TEST_CASE( gov13_get_objects_gates_pq_key_auths )
{
   const account_id_type acnt_id = create_gov13_pq_account( *this, "gov13obj" );
   graphene::app::database_api db_api( db );

   // Pre-activation (legacy format): pq_key_auths must not appear with entries in variants.
   {
      std::vector<object_id_type> ids{ object_id_type( acnt_id ) };
      auto objects = db_api.get_objects( ids, false );
      BOOST_REQUIRE_EQUAL( objects.size(), 1u );
      BOOST_REQUIRE( objects[0].is_object() );
      const auto& obj = objects[0].get_object();
      BOOST_REQUIRE( obj.contains( "owner" ) );
      const auto& owner_var = obj[ "owner" ];
      BOOST_REQUIRE( owner_var.is_object() );
      const auto& owner_obj = owner_var.get_object();
      // Under legacy, pq_key_auths key may exist but must be empty.
      if( owner_obj.contains( "pq_key_auths" ) )
      {
         const auto& pka = owner_obj[ "pq_key_auths" ];
         BOOST_CHECK( pka.is_null() || pka.get_object().size() == 0u );
      }
   }

   // Activate PQ serialization (register witness PQ keys per GOV-9).
   register_all_witness_pq_keys( db, "gov13obj-witness-pq" );
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
   });
   generate_block();

   // Current format: pq_key_auths must appear with the PQ key.
   {
      std::vector<object_id_type> ids{ object_id_type( acnt_id ) };
      auto objects = db_api.get_objects( ids, false );
      BOOST_REQUIRE_EQUAL( objects.size(), 1u );
      BOOST_REQUIRE( objects[0].is_object() );
      const auto& obj = objects[0].get_object();
      BOOST_REQUIRE( obj.contains( "owner" ) );
      const auto& owner_var = obj[ "owner" ];
      BOOST_REQUIRE( owner_var.is_object() );
      const auto& owner_obj = owner_var.get_object();
      BOOST_REQUIRE( owner_obj.contains( "pq_key_auths" ) );
      const auto& pka = owner_obj[ "pq_key_auths" ];
      BOOST_REQUIRE( pka.is_object() );
      BOOST_CHECK_EQUAL( pka.get_object().size(), 1u );
   }
}

BOOST_AUTO_TEST_CASE( gov13_get_full_accounts_gates_pq_key_auths )
{
   const account_id_type acnt_id = create_gov13_pq_account( *this, "gov13full" );
   graphene::app::application_options opt = app.get_options();
   graphene::app::database_api db_api( db, &opt );

   // Pre-activation (legacy format): to_variant must not include pq_key_auths entries.
   {
      auto accounts = db_api.get_full_accounts( { "gov13full" }, false );
      BOOST_REQUIRE_EQUAL( accounts.size(), 1u );
      const auto& acnt = accounts.begin()->second;
      auto v = acnt.account.to_variant();
      BOOST_REQUIRE( v.is_object() );
      auto owner_var = v.get_object()[ "owner" ];
      BOOST_REQUIRE( owner_var.is_object() );
      auto owner_obj = owner_var.get_object();
      if( owner_obj.contains( "pq_key_auths" ) )
      {
         const auto& pka = owner_obj[ "pq_key_auths" ];
         BOOST_CHECK( pka.is_null() || pka.get_object().size() == 0u );
      }
   }

   // Activate PQ serialization (register witness PQ keys per GOV-9).
   register_all_witness_pq_keys( db, "gov13full-witness-pq" );
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
   });
   generate_block();

   // Current format: to_variant must include pq_key_auths with the PQ key.
   {
      auto accounts = db_api.get_full_accounts( { "gov13full" }, false );
      BOOST_REQUIRE_EQUAL( accounts.size(), 1u );
      const auto& acnt = accounts.begin()->second;
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
      auto v = acnt.account.to_variant();
      BOOST_REQUIRE( v.is_object() );
      auto owner_var = v.get_object()[ "owner" ];
      BOOST_REQUIRE( owner_var.is_object() );
      auto owner_obj = owner_var.get_object();
      BOOST_REQUIRE( owner_obj.contains( "pq_key_auths" ) );
      const auto& pka = owner_obj[ "pq_key_auths" ];
      BOOST_REQUIRE( pka.is_object() );
      BOOST_CHECK_EQUAL( pka.get_object().size(), 1u );
   }
}

BOOST_AUTO_TEST_CASE( gov13_transaction_preserves_pq_signatures_under_current_format )
{
   const account_id_type acnt_id = create_gov13_pq_account( *this, "gov13trx" );

   // Activate PQ serialization (register witness PQ keys per GOV-9).
   register_all_witness_pq_keys( db, "gov13trx-witness-pq" );
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
   });
   generate_block();

   // Build and sign a PQ transfer.
   auto sk = make_gov13_pq_key( "gov13trx-seed" );
   auto pq_key = make_gov13_pq_key( "gov13trx-key" );
   (void)sk; (void)pq_key;

   transfer_operation xfer_op;
   xfer_op.from = acnt_id;
   xfer_op.to = account_id_type();
   xfer_op.amount = asset( 1000 );
   xfer_op.memo = fc::optional<memo_data>();

   signed_transaction xfer_trx;
   xfer_trx.operations.push_back( xfer_op );
   xfer_trx.expiration = db.head_block_time() + fc::seconds( 60 );
   xfer_trx.validate();

   // Sign with a PQ key matching an authority key.
   std::array<unsigned char, 32> seed_arr{};
   std::memcpy( seed_arr.data(), fc::sha256::hash( "gov13trx-sign-seed" ).data(), 32 );
   auto pq_sk = fc::mldsa87_private_key::from_seed( seed_arr );
   fc::mldsa87_public_key pq_pk = pq_sk.public_key();
   pq_public_key_type signing_pk( 0, pq_pk.data() );

   fc::sha256::encoder enc;
   fc::raw::pack( enc, xfer_trx.pq_leg_digest( db.get_chain_id() ) );
   fc::raw::pack( enc, signing_pk.key_id() );
   fc::sha256 per_key_digest = enc.result();
   std::vector<char> msg( per_key_digest.data(),
                          per_key_digest.data() + per_key_digest.data_size() );
   std::vector<char> sig = pq_sk.sign( msg );
   xfer_trx.pq_signatures.value.push_back(
      pq_signature_type( 0, signing_pk.key_id(), sig ) );

   // Simulate get_item transaction branch: pack under current format,
   // pq_signatures must be preserved.
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( xfer_trx );
      auto unpacked = fc::raw::unpack< signed_transaction >( packed );
      BOOST_CHECK_EQUAL( unpacked.pq_signatures.value.size(), 1u );
   }

   // Under legacy format, pq_signatures must emit zero bytes.
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( xfer_trx );
      auto unpacked = fc::raw::unpack< signed_transaction >( packed );
      BOOST_CHECK_EQUAL( unpacked.pq_signatures.value.size(), 0u );
   }
}

BOOST_AUTO_TEST_SUITE_END()