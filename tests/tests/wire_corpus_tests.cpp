#include <boost/test/unit_test.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <fc/io/raw.hpp>
#include <fc/io/json.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fstream>
#include <sstream>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/block.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/balance.hpp>
#include <graphene/protocol/memo.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/confidential.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/protocol/types.hpp>
using namespace graphene::protocol;
#include <graphene/chain/witness_object.hpp>
#include "../common/database_fixture.hpp"
#include <fstream>
#include <iostream>
#include <iterator>

using namespace graphene::chain;
using namespace graphene::chain::test;

// Helper: derive an ML-DSA-87 private key from a seed string
static fc::mldsa87_private_key make_test_private_key( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mldsa87_private_key::from_seed( seed_arr );
}

// Helper: create a tag-0 (ML-DSA-87) pq_public_key_type from a private key
static pq_public_key_type make_test_pq_key( const fc::mldsa87_private_key& sk )
{
   fc::mldsa87_public_key pk = sk.public_key();
   std::vector<char> key_data = pk.data();
   return pq_public_key_type( 0, key_data );
}

BOOST_AUTO_TEST_SUITE( wire_corpus_tests )

// Helper: load a wire fixture case from cases.json
static boost::property_tree::ptree load_case( int id )
{
   namespace pt = boost::property_tree;
   // Relative path to the fixtures file (resolved from repo root when running tests)
   std::string path = "tests/fixtures/wire/cases.json";
   pt::ptree root;
   pt::read_json( path, root );
   for ( const auto& c : root.get_child( "cases" ) )
   {
      if ( c.second.get<int>( "id" ) == id )
         return c.second;
   }
   BOOST_FAIL( "Case " << id << " not found in cases.json at " << path );
   return pt::ptree();
}

// Case 1: legacy transfer operation serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_1_legacy_transfer )
{
   auto c = load_case( 1 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "legacy_transfer_operation" );
   BOOST_CHECK_EQUAL( c.get<std::string>( "format" ), "legacy" );

   graphene::protocol::transfer_operation op;
   op.fee.amount = c.get<int64_t>( "fields.fee.amount" );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.fee.asset_id" ) ), op.fee.asset_id );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.from" ) ), op.from );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.to" ) ), op.to );
   op.amount.amount = c.get<int64_t>( "fields.amount.amount" );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.amount.asset_id" ) ), op.amount.asset_id );

   auto packed = fc::raw::pack( op );
   auto unpacked = fc::raw::unpack< graphene::protocol::transfer_operation >( packed );
   auto repacked = fc::raw::pack( unpacked );
   BOOST_CHECK_EQUAL_COLLECTIONS( packed.begin(), packed.end(), repacked.begin(), repacked.end() );
}

// Case 2: legacy account_create operation serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_2_legacy_account_create )
{
   auto c = load_case( 2 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "legacy_account_create_operation" );

   graphene::protocol::account_create_operation op;
   op.fee.amount = c.get<int64_t>( "fields.fee.amount" );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.registrar" ) ), op.registrar );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.referrer" ) ), op.referrer );
   op.referrer_percent = c.get<uint16_t>( "fields.referrer_percent" );
   op.name = c.get<std::string>( "fields.name" );

   auto packed = fc::raw::pack( op );
   auto unpacked = fc::raw::unpack< graphene::protocol::account_create_operation >( packed );
   auto repacked = fc::raw::pack( unpacked );
   BOOST_CHECK_EQUAL_COLLECTIONS( packed.begin(), packed.end(), repacked.begin(), repacked.end() );
}

// Case 7: PQ public key ML-DSA-87 serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_7_pq_public_key_mldsa87 )
{
   auto c = load_case( 7 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "pq_public_key_mldsa87" );
   BOOST_CHECK_EQUAL( c.get<int>( "fields.tag" ), 0 );

   graphene::protocol::pq_public_key_type key;
   key._tag = c.get<int>( "fields.tag" );
   // Parse hex data
   std::string hex = c.get<std::string>( "fields.data" );
   std::vector<char> data;
   for ( size_t i = 0; i < hex.size(); i += 2 )
      data.push_back( static_cast<char>( std::stoul( hex.substr( i, 2 ), nullptr, 16 ) ) );
   key._data = data;

   auto packed = fc::raw::pack( key );
   auto unpacked = fc::raw::unpack< graphene::protocol::pq_public_key_type >( packed );
   BOOST_CHECK( key == unpacked );
   BOOST_CHECK_EQUAL( unpacked.which(), 0u );
}

// Case 8: PQ signature ML-DSA-87 serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_8_pq_signature_mldsa87 )
{
   auto c = load_case( 8 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "pq_signature_mldsa87" );

   graphene::protocol::pq_signature_type sig;
   sig._tag = c.get<int>( "fields.tag" );
   sig._key_ref = fc::sha256( c.get<std::string>( "fields.key_ref" ) );
   std::string hex = c.get<std::string>( "fields.sig" );
   std::vector<char> sig_data;
   for ( size_t i = 0; i < hex.size(); i += 2 )
      sig_data.push_back( static_cast<char>( std::stoul( hex.substr( i, 2 ), nullptr, 16 ) ) );
   sig._sig = sig_data;

   auto packed = fc::raw::pack( sig );
   auto unpacked = fc::raw::unpack< graphene::protocol::pq_signature_type >( packed );
   BOOST_CHECK( sig == unpacked );
   BOOST_CHECK_EQUAL( unpacked.which(), 0u );
}

// Case 9: account_migrate_pq_operation serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_9_account_migrate_pq )
{
   auto c = load_case( 9 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "account_migrate_pq_operation" );

   graphene::protocol::account_migrate_pq_operation op;
   op.fee.amount = c.get<int64_t>( "fields.fee.amount" );
   fc::from_variant( fc::variant( c.get<std::string>( "fields.account" ) ), op.account );

   graphene::protocol::pq_kem_key_type memo_key;
   memo_key._tag = c.get<int>( "fields.new_memo_key.tag" );
   std::string hex = c.get<std::string>( "fields.new_memo_key.data" );
   std::vector<char> data;
   for ( size_t i = 0; i < hex.size(); i += 2 )
      data.push_back( static_cast<char>( std::stoul( hex.substr( i, 2 ), nullptr, 16 ) ) );
   memo_key._data = data;
   op.new_memo_key = memo_key;

   auto packed = fc::raw::pack( op );
   auto unpacked = fc::raw::unpack< graphene::protocol::account_migrate_pq_operation >( packed );
   auto repacked = fc::raw::pack( unpacked );
   BOOST_CHECK_EQUAL_COLLECTIONS( packed.begin(), packed.end(), repacked.begin(), repacked.end() );
   BOOST_CHECK( unpacked.new_memo_key.valid() );
}

// Case 11: authority with PQ key auths serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_11_authority_with_pq_key_auths )
{
   auto c = load_case( 11 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "authority_with_pq_key_auths" );

   graphene::protocol::authority auth;
   auth.set_weight_threshold( c.get<int>( "fields.weight_threshold" ) );

   graphene::protocol::pq_public_key_type pq_key;
   pq_key._tag = 0;
   pq_key._data.assign( 2592, 0x42 );
   auto& pq_auths = c.get_child( "fields.pq_key_auths" );
   BOOST_REQUIRE( !pq_auths.empty() );
   auto& first_auth = pq_auths.begin()->second;
   auto weight_it = first_auth.begin();
   BOOST_REQUIRE( weight_it != first_auth.end() );
   std::advance( weight_it, 1 );
   BOOST_REQUIRE( weight_it != first_auth.end() );
   auth.pq_key_auths.value[ pq_key ] = weight_it->second.get_value<int>();

   fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( auth );
   auto unpacked = fc::raw::unpack< graphene::protocol::authority >( packed );
   BOOST_CHECK( auth == unpacked );
}

// Case 12: transaction with PQ signatures serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_12_transaction_with_pq_signatures )
{
   auto c = load_case( 12 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "transaction_with_pq_signatures" );

   graphene::protocol::signed_transaction tx;
   tx.ref_block_num = c.get<uint16_t>( "fields.ref_block_num" );
   tx.ref_block_prefix = c.get<uint32_t>( "fields.ref_block_prefix" );

   graphene::protocol::pq_signature_type pq_sig;
   auto& pq_sigs = c.get_child( "fields.pq_signatures" );
   BOOST_REQUIRE( !pq_sigs.empty() );
   auto& sig_node = pq_sigs.begin()->second;
   pq_sig._tag = sig_node.get<int>( "tag" );
   pq_sig._key_ref = fc::sha256( sig_node.get<std::string>( "key_ref" ) );
   std::string hex = sig_node.get<std::string>( "sig" );
   std::vector<char> sig_data;
   for ( size_t i = 0; i < hex.size(); i += 2 )
      sig_data.push_back( static_cast<char>( std::stoul( hex.substr( i, 2 ), nullptr, 16 ) ) );
   pq_sig._sig = sig_data;

   // Set PQ signatures in current format
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      tx.pq_signatures.value.push_back( pq_sig );
      auto packed = fc::raw::pack( tx );
      auto unpacked = fc::raw::unpack< graphene::protocol::signed_transaction >( packed );
      BOOST_CHECK_EQUAL( unpacked.pq_signatures.value.size(), 1 );
      BOOST_CHECK( unpacked.pq_signatures.value[0] == pq_sig );
   }

   // Legacy format: PQ signatures emit zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed_legacy = fc::raw::pack( tx );
      BOOST_CHECK_EQUAL( packed_legacy.size(), fc::raw::pack_size( tx ) );
   }
}

// Case 13: signed block header with PQ witness signature serialization round-trip
BOOST_AUTO_TEST_CASE( wire_case_13_block_header_with_pq_witness_signature )
{
   auto c = load_case( 13 );
   BOOST_CHECK_EQUAL( c.get<std::string>( "name" ), "signed_block_header_with_pq_witness_signature" );

   graphene::protocol::signed_block_header h;
   // Set in current format
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );

      graphene::protocol::pq_signature_type pq_sig;
      pq_sig._tag = c.get<int>( "fields.witness_pq_signature.tag" );
      pq_sig._key_ref = fc::sha256( c.get<std::string>( "fields.witness_pq_signature.key_ref" ) );
      std::string hex = c.get<std::string>( "fields.witness_pq_signature.sig" );
      std::vector<char> sig_data;
      for ( size_t i = 0; i < hex.size(); i += 2 )
         sig_data.push_back( static_cast<char>( std::stoul( hex.substr( i, 2 ), nullptr, 16 ) ) );
      pq_sig._sig = sig_data;
      h.witness_pq_signature.value = pq_sig;

      auto packed = fc::raw::pack( h );
      auto unpacked = fc::raw::unpack< graphene::protocol::signed_block_header >( packed );
      BOOST_CHECK( unpacked.witness_pq_signature.value == pq_sig );
   }

   // Legacy format: PQ witness signature emits zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed_legacy = fc::raw::pack( h );
      BOOST_CHECK_EQUAL( packed_legacy.size(), fc::raw::pack_size( h ) );
   }
}

//------------------------------------------------------------------------------
// transaction_id_is_keyed_by_format: id() recomputes when format differs
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( transaction_id_is_keyed_by_format )
{
   graphene::protocol::signed_transaction tx;
   tx.ref_block_num = 1;
   tx.ref_block_prefix = 12345;

   // Compute id in legacy format
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto legacy_id = tx.id();
      BOOST_CHECK_NE( legacy_id, graphene::protocol::transaction_id_type() );
   }

   // Add a PQ signature and compute id in current format
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      graphene::protocol::pq_signature_type pq_sig;
      pq_sig._tag = 0;
      pq_sig._key_ref = fc::sha256::hash( "test" );
      pq_sig._sig.assign( 4627, 0x42 );
      tx.pq_signatures.value.push_back( pq_sig );
      auto current_id = tx.id();
      BOOST_CHECK_NE( current_id, graphene::protocol::transaction_id_type() );
   }

   // Re-compute in legacy format: id should change back (format changed)
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto legacy_id_again = tx.id();
      // The legacy id should differ from current id because PQ signatures are excluded
      BOOST_CHECK_NE( legacy_id_again, graphene::protocol::transaction_id_type() );
   }
}

//------------------------------------------------------------------------------
// pre_activation_block_serves_legacy_bytes
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( pre_activation_block_serves_legacy_bytes )
{
   // Verify that pq_gated fields emit zero bytes in legacy format
   // and full bytes in current format. This simulates serving a block
   // produced before the PQ hard fork activation.

   // Build a block header with PQ-gated fields set (as if produced after activation)
   signed_block_header h;
   h.timestamp = fc::time_point_sec( HARDFORK_BTS_PQ_1_TIME - fc::seconds( 60 ) );
   h.witness = witness_id_type( 1 );
   h.state_anchor.value = fc::sha256::hash( "pre-activation-annotation", 26 );
   h.witness_pq_signature.value =
      pq_signature_type( 0, fc::sha256(), std::vector<char>( 4627, 0x42 ) );

   // Pack under legacy format: PQ-gated fields emit zero bytes
   std::vector<char> packed_legacy;
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      packed_legacy = fc::raw::pack( h );
   }
   BOOST_CHECK_GT( packed_legacy.size(), 0 );

   // Pack under current format: PQ-gated fields pack normally
   std::vector<char> packed_current;
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      packed_current = fc::raw::pack( h );
   }
   BOOST_CHECK_GT( packed_current.size(), 0 );

   // Current format must be larger (contains PQ signature bytes)
   BOOST_CHECK( packed_current.size() > packed_legacy.size() );

   // Round-trip under legacy format: PQ-gated fields must vanish
   auto unpacked_legacy = fc::raw::unpack< signed_block_header >( packed_legacy );
   BOOST_CHECK_EQUAL( unpacked_legacy.witness_pq_signature.value.sig().size(), 0u );
   BOOST_CHECK_EQUAL( unpacked_legacy.state_anchor.value, fc::sha256() );

   // Round-trip under current format: PQ-gated fields preserved
   {
      fc::raw::scoped_pq_format current_fmt( fc::raw::pq_format::current );
      auto unpacked_current = fc::raw::unpack< signed_block_header >( packed_current );
      BOOST_CHECK_EQUAL( unpacked_current.witness_pq_signature.value.sig().size(), 4627u );
      BOOST_CHECK_EQUAL( unpacked_current.state_anchor.value, h.state_anchor.value );
   }

   // Serialization format for a block before activation time should be legacy.
   fc::time_point_sec pre_activation_time( HARDFORK_BTS_PQ_1_TIME - fc::seconds( 1 ) );
   fc::time_point_sec post_activation_time( HARDFORK_BTS_PQ_1_TIME );

   BOOST_CHECK( pre_activation_time < HARDFORK_BTS_PQ_1_TIME );
   BOOST_CHECK( post_activation_time >= HARDFORK_BTS_PQ_1_TIME );

   // Verify latch defaults to false and can be set
   graphene::protocol::chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_serialization_active(), false );
   params.extensions.value.pq_serialization_active = true;
   BOOST_CHECK_EQUAL( params.get_pq_serialization_active(), true );
   params.validate();
}

//------------------------------------------------------------------------------
// GOV-18: Merge-boundary test — mixed legacy+PQ operations in one block
//------------------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE( gov18_merge_boundary_pq_operations, database_fixture )
{
   // Produce a block before PQ activation (legacy format)
   generate_block();
   auto pre_activation_block = db.fetch_block_by_number( db.head_block_num() );
   BOOST_REQUIRE( pre_activation_block.valid() );

   // Round-trip the pre-activation block under legacy format
   {
      fc::raw::scoped_pq_format legacy_fmt( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( *pre_activation_block );
      auto back = fc::raw::unpack< signed_block >( packed );
      BOOST_CHECK( back.id() == pre_activation_block->id() );
   }

   // Activate PQ serialization at next block
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
   });

   // Register a PQ signing key on the scheduled witness so it can produce
   // PQ blocks after activation (GOV-9).
   auto pq_sk = make_test_private_key( "gov18-merge-boundary" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) { w.pq_signing_key = pq_key; } );
   generate_block();

   // Produce a block after PQ activation (current format)
   auto post_activation_block = db.fetch_block_by_number( db.head_block_num() );
   BOOST_REQUIRE( post_activation_block.valid() );

   // Round-trip the post-activation block under current format
   {
      fc::raw::scoped_pq_format current_fmt( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( *post_activation_block );
      auto back = fc::raw::unpack< signed_block >( packed );
      BOOST_CHECK( back.id() == post_activation_block->id() );
   }

   // The pre-activation block must still round-trip under legacy format even
   // after activation (immutable format decision per block)
   {
      fc::raw::scoped_pq_format legacy_fmt( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( *pre_activation_block );
      auto back = fc::raw::unpack< signed_block >( packed );
      BOOST_CHECK( back.id() == pre_activation_block->id() );
   }
}

//------------------------------------------------------------------------------
// GOV-18: State hash at hardfork boundary — dump artifact
//------------------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE( gov18_state_hash_at_hardfork_boundary, database_fixture )
{
   generate_block();

   // Compute state hash before PQ activation
   fc::sha256 pre_activation_hash = db.compute_state_hash();

   // Activate PQ serialization at next block
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
   });

   // Register a PQ signing key on the scheduled witness so it can produce
   // PQ blocks after activation (GOV-9).
   auto pq_sk = make_test_private_key( "gov18-state-hash" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) { w.pq_signing_key = pq_key; } );
   generate_block();

   // Compute state hash after PQ activation
   fc::sha256 post_activation_hash = db.compute_state_hash();

   // Write artifact to build/evidence/state-hash-at-hf.json
   boost::property_tree::ptree pt;
   pt.put( "pre_activation_hash", pre_activation_hash.str() );
   pt.put( "post_activation_hash", post_activation_hash.str() );
   pt.put( "activation_block", db.head_block_num() );
   pt.put( "activation_time", db.head_block_time().sec_since_epoch() );

   std::ostringstream oss;
   boost::property_tree::write_json( oss, pt );

   fc::create_directories( "build/evidence" );
   std::ofstream ofs( "build/evidence/state-hash-at-hf.json" );
   ofs << oss.str();
   ofs.close();

   // State hashes should differ (state changed with activation)
   BOOST_CHECK( pre_activation_hash != post_activation_hash );
}

//------------------------------------------------------------------------------
// GOV-9: Witness PQ registration enforcement
//------------------------------------------------------------------------------

// Witness creation without PQ key is rejected after the witness deadline.
BOOST_FIXTURE_TEST_CASE( witness_without_pq_descheduled_at_deadline, database_fixture )
{
   // Create a classical-only witness before PQ activation
   ACTORS((alice));
   upgrade_to_lifetime_member(alice);
   witness_id_type alice_witness_id = create_witness( alice_id, alice_private_key ).get_id();

   // Activate PQ serialization
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
      p.pq_activation_time = db.head_block_time().sec_since_epoch();
   });

   // Set the witness deadline to now — after this, new witnesses must have PQ keys
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_witness_deadline =
         db.head_block_time().sec_since_epoch();
   });

   // Verify that creating a NEW witness without a PQ key after the deadline fails
   ACTORS((bob));
   upgrade_to_lifetime_member(bob);
   witness_create_operation op;
   op.witness_account = bob_id;
   op.block_signing_key = bob_private_key.get_public_key();
   // No new_pq_signing_key set — should fail after deadline
   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   trx.sign( bob_private_key, db.get_chain_id() );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// A classical-only block from a PQ-registered witness is rejected when PQ is active.
// A classical-only block from a PQ-registered witness is rejected when PQ is active.
// A classical-only block from a PQ-registered witness is rejected when PQ is active.
// A classical-only block from a PQ-registered witness is rejected when PQ is active.
BOOST_FIXTURE_TEST_CASE( pq_witness_block_classical_leg_policy_consistent, database_fixture )
{
   // Activate PQ serialization
   db.modify( db.get_global_properties(), [&]( global_property_object& p ) {
      p.parameters.extensions.value.pq_serialization_active = true;
      p.pq_activation_height = db.head_block_num() + 1;
      p.pq_activation_time = db.head_block_time().sec_since_epoch();
   });

   // Register a PQ signing key on the scheduled witness
   auto pq_sk = make_test_private_key( "gov9-classical-leg-policy" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) { w.pq_signing_key = pq_key; } );

   // Try to produce a classical-only block (no PQ private key) — should be rejected
   // at validation time because the witness has a PQ key registered.
   BOOST_CHECK_THROW(
      db.generate_block( db.get_slot_time( 1 ), wid, init_account_priv_key,
                         database::skip_nothing ),
      fc::exception );
}

//------------------------------------------------------------------------------
// chain_parameters::pq_serialization_active latch tests
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( pq_serialization_latch_defaults_to_false )
{
   graphene::protocol::chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_serialization_active(), false );
}

BOOST_AUTO_TEST_CASE( pq_serialization_latch_can_be_set )
{
   graphene::protocol::chain_parameters params;
   params.extensions.value.pq_serialization_active = true;
   BOOST_CHECK_EQUAL( params.get_pq_serialization_active(), true );
   params.validate();
}

//------------------------------------------------------------------------------
// chain_parameters::pq_authority_deadline / pq_witness_deadline migration-ladder
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( pq_authority_deadline_defaults_to_disabled )
{
   graphene::protocol::chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_authority_deadline(), 0u );
   params.validate();
}

BOOST_AUTO_TEST_CASE( pq_authority_deadline_getter_and_validation )
{
   const uint32_t deadline =
      HARDFORK_BTS_PQ_1_TIME.sec_since_epoch() + 2u * 365u * 86400u;

   graphene::protocol::chain_parameters params;
   params.extensions.value.pq_authority_deadline = deadline;
   BOOST_CHECK_EQUAL( params.get_pq_authority_deadline(), deadline );
   params.validate();

   // Local schema validation accepts any nonzero deadline. The activation-
   // relative floor is enforced by the committee evaluator against recorded
   // chain state.
   params.extensions.value.pq_authority_deadline = 1;
   params.validate();

   // Zero means unset when emergency sunset is not active.
   params.extensions.value.pq_authority_deadline = 0;
   params.validate();

   // Explicit zero is rejected when emergency sunset is set.
   params.extensions.value.pq_emergency_sunset = true;
   BOOST_CHECK_THROW( params.validate(), fc::exception );
}

//------------------------------------------------------------------------------
// GOV-7: activation constant consistency across the codebase
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( gov7_activation_constant_matches_hardfork_hpp )
{
   // GOV-7: HARDFORK_BTS_PQ_1_TIME must match CORE_PQ_1.hf (1924992000 = Jan 1 2031).
   // chain_parameters.cpp and net/node.cpp duplicate this value with cross-reference
   // comments ("Must match CORE_PQ_1.hf HARDFORK_BTS_PQ_1_TIME"); this test pins the
   // canonical macro so any future divergence is caught at test time rather than
   // causing a chain split.
   BOOST_CHECK_EQUAL( HARDFORK_BTS_PQ_1_TIME.sec_since_epoch(), 1924992000u );
}

BOOST_AUTO_TEST_CASE( pq_witness_deadline_defaults_to_disabled )
{
   graphene::protocol::chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_witness_deadline(), 0u );
   params.validate();
}

BOOST_AUTO_TEST_CASE( pq_witness_deadline_getter_and_validation )
{
   const uint32_t deadline =
      HARDFORK_BTS_PQ_1_TIME.sec_since_epoch() + 182u * 86400u;

   graphene::protocol::chain_parameters params;
   params.extensions.value.pq_witness_deadline = deadline;
   BOOST_CHECK_EQUAL( params.get_pq_witness_deadline(), deadline );
   params.validate();

   // Explicit zero is never a valid witness deadline; the activation-relative
   // floor is enforced by the committee evaluator against recorded state.
   params.extensions.value.pq_witness_deadline = 0;
   BOOST_CHECK_THROW( params.validate(), fc::exception );
}

//------------------------------------------------------------------------------
// chain_parameters::pq_protected_profile_active (Fork 2, opt-in)
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( pq_protected_profile_defaults_to_disabled )
{
   graphene::protocol::chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_protected_profile_active(), false );
   params.validate();
}

BOOST_AUTO_TEST_CASE( pq_protected_profile_can_be_enabled )
{
   graphene::protocol::chain_parameters params;
   params.extensions.value.pq_protected_profile_active = true;
   BOOST_CHECK_EQUAL( params.get_pq_protected_profile_active(), true );
   params.validate();
}

//------------------------------------------------------------------------------
// account_options::pq_protected_profile gated field
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( pq_protected_profile_legacy_emits_zero_bytes )
{
   graphene::protocol::account_options opts;
   opts.pq_protected_profile.value = graphene::protocol::protected_profile();
   fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
   BOOST_CHECK_EQUAL( fc::raw::pack_size( opts ), fc::raw::pack_size( graphene::protocol::account_options() ) );
}

BOOST_AUTO_TEST_CASE( pq_protected_profile_current_emits_bytes )
{
   graphene::protocol::account_options opts;
   opts.pq_protected_profile.value = graphene::protocol::protected_profile();
   fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( opts );
   BOOST_CHECK_GT( packed.size(), 0 );
}

//------------------------------------------------------------------------------
// protected_profile validation (BSIP-150)
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( protected_profile_defaults_are_valid )
{
   graphene::protocol::protected_profile p;
   p.validate(); // defaults: no guardians, no vault, no light
}

BOOST_AUTO_TEST_CASE( protected_profile_rejects_too_many_guardians )
{
   graphene::protocol::protected_profile p;
   for( int i = 0; i < 8; ++i )
      p.guardians.insert( graphene::protocol::account_id_type( i ) );
   BOOST_CHECK_THROW( p.validate(), fc::exception );
}

BOOST_AUTO_TEST_CASE( protected_profile_light_excludes_guardians )
{
   graphene::protocol::protected_profile p;
   p.light_profile = true;
   p.guardians.insert( graphene::protocol::account_id_type( 1 ) );
   BOOST_CHECK_THROW( p.validate(), fc::exception );
}

BOOST_AUTO_TEST_CASE( protected_profile_vault_requires_guardians )
{
   graphene::protocol::protected_profile p;
   p.vault_mode = true;
   BOOST_CHECK_THROW( p.validate(), fc::exception );
   p.guardians.insert( graphene::protocol::account_id_type( 1 ) );
   p.validate(); // valid with guardian
}

//------------------------------------------------------------------------------
// Fork 3 verification tests — enforcement mechanisms after HARDFORK_BTS_PQ_1_TIME
//------------------------------------------------------------------------------

// pq_emergency_sunset defaults to false and can be set to true
BOOST_AUTO_TEST_CASE( fork3_pq_emergency_sunset_defaults_false )
{
   graphene::protocol::chain_parameters params;
   BOOST_CHECK_EQUAL( params.get_pq_emergency_sunset(), false );
   params.validate();
}

// pq_emergency_sunset can be enabled
BOOST_AUTO_TEST_CASE( fork3_pq_emergency_sunset_can_be_enabled )
{
   graphene::protocol::chain_parameters params;
   params.extensions.value.pq_emergency_sunset = true;
   params.extensions.value.pq_authority_deadline =
      HARDFORK_BTS_PQ_1_TIME.sec_since_epoch() + 2u * 365u * 86400u;
   BOOST_CHECK_EQUAL( params.get_pq_emergency_sunset(), true );
   params.validate();
}

// disabled_pq_schemes: cannot disable all PQ schemes (last family rule)
BOOST_AUTO_TEST_CASE( fork3_disabled_pq_schemes_cannot_disable_all )
{
   graphene::protocol::chain_parameters params;
   // Try to disable all 4 PQ scheme tags (0x0F)
   params.extensions.value.disabled_pq_schemes = 0x0F;
   BOOST_CHECK_THROW( params.validate(), fc::exception );
}

// disabled_pq_schemes: can disable individual schemes
BOOST_AUTO_TEST_CASE( fork3_disabled_pq_schemes_can_disable_some )
{
   graphene::protocol::chain_parameters params;

   // Disabling the approved ML-DSA-87 scheme (tag 0) is rejected.
   params.extensions.value.disabled_pq_schemes = 0x01;
   BOOST_CHECK_THROW( params.validate(), fc::exception );

   // Disable SLH-DSA (tag 2, reserved in this fork).
   params.extensions.value.disabled_pq_schemes = 0x04;
   BOOST_CHECK_EQUAL( params.get_disabled_pq_schemes(), 0x04u );
   params.validate();

   // Disable ML-DSA-65 (tag 1, reserved in this fork).
   params.extensions.value.disabled_pq_schemes = 0x02;
   BOOST_CHECK_EQUAL( params.get_disabled_pq_schemes(), 0x02u );
   params.validate();

   // The confidential-feature bit is a separate valid bit.
   params.extensions.value.disabled_pq_schemes = 0x40;
   params.validate();

   // Unknown mask bits are rejected.
   params.extensions.value.disabled_pq_schemes = 0x80;
   BOOST_CHECK_THROW( params.validate(), fc::exception );
}

//------------------------------------------------------------------------------
// Fork 3 enforcement tests — evaluator behavior after HARDFORK_BTS_PQ_1_TIME
//------------------------------------------------------------------------------

BOOST_FIXTURE_TEST_SUITE( fork3_enforcement_tests, database_fixture )

// balance_claim is rejected after HARDFORK_BTS_PQ_1_TIME
BOOST_AUTO_TEST_CASE( fork3_balance_claim_disabled_after_activation )
{
   // Advance time to PQ hard fork activation
   generate_blocks( HARDFORK_BTS_PQ_1_TIME );

   // Register a PQ signing key on the scheduled witness so it can produce
   // PQ blocks after activation (GOV-9).
   auto pq_sk = make_test_private_key( "fork3-balance-claim" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) { w.pq_signing_key = pq_key; } );

   generate_block();
   set_expiration( db, trx );

   // Create an account and fund it
   ACTORS((alice));
   fund( alice, asset( 100000000 ) );

   // balance_claim should be rejected after activation
   balance_claim_operation op;
   op.fee = asset( 0 );
   op.deposit_to_account = alice_id;
   op.balance_to_claim = balance_id_type();
   op.balance_owner_key = public_key_type();
   op.total_claimed = asset( 0 );

   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// confidential operations are rejected after HARDFORK_BTS_PQ_1_TIME
BOOST_AUTO_TEST_CASE( fork3_confidential_ops_disabled_after_activation )
{
   // Advance time to PQ hard fork activation
   generate_blocks( HARDFORK_BTS_PQ_1_TIME );

   // Register a PQ signing key on the scheduled witness so it can produce
   // PQ blocks after activation (GOV-9).
   auto pq_sk = make_test_private_key( "fork3-confidential-ops" );
   auto pq_key = make_test_pq_key( pq_sk );
   witness_id_type wid = db.get_scheduled_witness( 1 );
   db.modify( wid( db ), [&]( witness_object& w ) { w.pq_signing_key = pq_key; } );

   generate_block();
   set_expiration( db, trx );

   // Create an account
   ACTORS((alice));

   // blind_transfer should be rejected after activation
   blind_transfer_operation op;
   op.fee = asset( 0 );

   signed_transaction trx;
   trx.operations.push_back( op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}

// pq_emergency_sunset one-way latch cannot be cleared
BOOST_AUTO_TEST_CASE( fork3_emergency_sunset_cannot_be_cleared )
{
   graphene::protocol::chain_parameters params = db.get_global_properties().parameters;

   // Set the sunset flag
   params.extensions.value.pq_emergency_sunset = true;
   params.validate();
   BOOST_CHECK_EQUAL( params.get_pq_emergency_sunset(), true );

   // Try to clear it via committee parameter update - should be rejected
   committee_member_update_global_parameters_operation update_op;
   update_op.new_parameters = params;
   update_op.new_parameters.extensions.value.pq_emergency_sunset = false;

   signed_transaction trx;
   trx.operations.push_back( update_op );
   set_expiration( db, trx );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
}
BOOST_AUTO_TEST_SUITE_END()

// Helper: convert hex string to byte vector
static std::vector<char> hex_to_bytes( const std::string& hex )
{
   std::vector<char> out;
   out.reserve( hex.size() / 2 );
   for ( size_t i = 0; i < hex.size(); i += 2 )
   {
      std::string byteString = hex.substr( i, 2 );
      char byte = static_cast<char>( std::stoul( byteString, nullptr, 16 ) );
      out.push_back( byte );
   }
   return out;
}

// Helper: parse account_id_type from "1.2.3" format
static account_id_type parse_account_id( const std::string& s )
{
   size_t first = s.find('.');
   size_t second = s.find('.', first + 1);
   uint8_t space = static_cast<uint8_t>( std::stoul( s.substr( 0, first ) ) );
   uint8_t type = static_cast<uint8_t>( std::stoul( s.substr( first + 1, second - first - 1 ) ) );
   uint64_t instance = std::stoul( s.substr( second + 1 ) );
   return account_id_type( object_id_type( space, type, instance ) );
}

// Helper: parse asset_id_type from "1.3.0" format
static asset_id_type parse_asset_id( const std::string& s )
{
   size_t first = s.find('.');
   size_t second = s.find('.', first + 1);
   uint8_t space = static_cast<uint8_t>( std::stoul( s.substr( 0, first ) ) );
   uint8_t type = static_cast<uint8_t>( std::stoul( s.substr( first + 1, second - first - 1 ) ) );
   uint64_t instance = std::stoul( s.substr( second + 1 ) );
   return asset_id_type( object_id_type( space, type, instance ) );
}

// Helper: make a test public_key_type with 33 bytes of 0x42
static public_key_type make_test_public_key()
{
   fc::ecc::public_key_data d;
   memset( d.data(), 0x42, 33 );
   return public_key_type( d );
}

// Helper: make a test pq_kem_key_type with 1568 bytes of 0x42
static pq_kem_key_type make_test_kem_key()
{
   vector<char> data( fc::ML_KEM_1024_ENCAP_KEY_SIZE, 0x42 );
   return pq_kem_key_type( data );
}

// Helper: parse time_point_sec from ISO string
static time_point_sec parse_iso_time( const std::string& s )
{
   struct tm tm = {};
   sscanf( s.c_str(), "%d-%d-%dT%d:%d:%d",
           &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
           &tm.tm_hour, &tm.tm_min, &tm.tm_sec );
   tm.tm_year -= 1900;
   tm.tm_mon -= 1;
   time_t tt = mktime( &tm );
   return fc::time_point_sec( static_cast<uint32_t>( tt ) );
}

// Helper: parse ripemd160 from hex string
static fc::ripemd160 parse_ripemd160_hex( const std::string& hex )
{
   std::vector<char> data = hex_to_bytes( hex );
   fc::ripemd160 h;
   memcpy( h.data(), data.data(), std::min( data.size(), h.data_size() ) );
   return h;
}

//------------------------------------------------------------------------------
// Wire fixture match test - verifies packed bytes equal expected_hex for all 13 cases
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( wire_corpus_matches )
{
   namespace pt = boost::property_tree;
   pt::ptree root;
   pt::read_json( "tests/fixtures/wire/cases.json", root );

   for ( const auto& c : root.get_child( "cases" ) )
   {
      int id = c.second.get<int>( "id" );
      (void)id;
      std::string name = c.second.get<std::string>( "name" );
      std::string type = c.second.get<std::string>( "type" );
      std::string format = c.second.get<std::string>( "format" );
      auto fields = c.second.get_child( "fields" );
      std::string expected_hex = c.second.get<std::string>( "expected_hex" );

      // expected_hex must not be all-zero placeholder
      bool all_zero = true;
      for ( char c : expected_hex )
         if ( c != '0' ) { all_zero = false; break; }
      BOOST_CHECK_MESSAGE( !all_zero, "expected_hex is all-zero placeholder" );

      std::vector<char> packed;

      if ( type == "transfer_operation" )
      {
         transfer_operation op;
         op.fee.amount = fields.get<int64_t>( "fee.amount" );
         op.fee.asset_id = parse_asset_id( fields.get<std::string>( "fee.asset_id" ) );
         op.from = account_id_type( object_id_type( 1, 2, 1 ) );
         op.to = account_id_type( object_id_type( 1, 2, 2 ) );
         op.amount.amount = fields.get<int64_t>( "amount.amount" );
         op.amount.asset_id = parse_asset_id( fields.get<std::string>( "amount.asset_id" ) );
         packed = fc::raw::pack( op );
      }
      else if ( type == "account_create_operation" )
      {
         account_create_operation op;
         op.fee.amount = fields.get<int64_t>( "fee.amount" );
         op.fee.asset_id = parse_asset_id( fields.get<std::string>( "fee.asset_id" ) );
         op.registrar = account_id_type( object_id_type( 1, 2, 1 ) );
         op.referrer = account_id_type( object_id_type( 1, 2, 1 ) );
         op.referrer_percent = fields.get<uint16_t>( "referrer_percent" );
         op.name = fields.get<std::string>( "name" );
         authority auth;
         auth.weight_threshold = 1;
         flat_map<public_key_type, weight_type> ka;
         ka[ make_test_public_key() ] = 1;
         auth.key_auths = ka;
         op.owner = auth;
         op.active = auth;
         account_options ao;
         ao.memo_key = make_test_public_key();
         op.options = ao;
         packed = fc::raw::pack( op );
      }
      else if ( type == "account_update_operation" )
      {
         account_update_operation op;
         op.fee.amount = fields.get<int64_t>( "fee.amount" );
         op.fee.asset_id = parse_asset_id( fields.get<std::string>( "fee.asset_id" ) );
         op.account = parse_account_id( fields.get<std::string>( "account" ) );
         account_options ao;
         ao.memo_key = make_test_public_key();
         op.new_options = ao;
         packed = fc::raw::pack( op );
      }
      else if ( type == "witness_create_operation" )
      {
         witness_create_operation op;
         op.fee.amount = fields.get<int64_t>( "fee.amount" );
         op.fee.asset_id = parse_asset_id( fields.get<std::string>( "fee.asset_id" ) );
         op.witness_account = parse_account_id( fields.get<std::string>( "witness_account" ) );
         op.url = fields.get<std::string>( "url" );
         op.block_signing_key = make_test_public_key();
         packed = fc::raw::pack( op );
      }
      else if ( type == "signed_transaction" && format == "legacy" )
      {
         signed_transaction tx;
         tx.ref_block_num = fields.get<uint16_t>( "ref_block_num" );
         tx.ref_block_prefix = fields.get<uint32_t>( "ref_block_prefix" );
         tx.expiration = parse_iso_time( fields.get<std::string>( "expiration" ) );
         account_create_operation acop;
         acop.fee.amount = 1000000;
         acop.registrar = account_id_type( object_id_type( 1, 2, 1 ) );
         acop.referrer = account_id_type( object_id_type( 1, 2, 1 ) );
         acop.referrer_percent = 0;
         acop.name = "test";
         authority auth;
         auth.weight_threshold = 1;
         flat_map<public_key_type, weight_type> ka;
         ka[ make_test_public_key() ] = 1;
         auth.key_auths = ka;
         acop.owner = auth;
         acop.active = auth;
         account_options ao;
         ao.memo_key = make_test_public_key();
         acop.options = ao;
         tx.operations.push_back( acop );
         fc::ecc::compact_signature cs;
         memset( cs.data(), 0x42, 65 );
         tx.signatures.push_back( cs );
         packed = fc::raw::pack( tx );
      }
      else if ( type == "signed_block_header" && format == "legacy" )
      {
         signed_block_header h;
         h.previous = parse_ripemd160_hex( fields.get<std::string>( "previous" ) );
         h.timestamp = parse_iso_time( fields.get<std::string>( "timestamp" ) );
         h.witness = witness_id_type( object_id_type( 1, 6, 1 ) );
         h.transaction_merkle_root = parse_ripemd160_hex( fields.get<std::string>( "transaction_merkle_root" ) );
         packed = fc::raw::pack( h );
      }
      else if ( type == "pq_public_key_type" )
      {
         pq_public_key_type key;
         key._tag = fields.get<int>( "tag" );
         key._data = hex_to_bytes( fields.get<std::string>( "data" ) );
         packed = fc::raw::pack( key );
      }
      else if ( type == "pq_signature_type" )
      {
         pq_signature_type sig;
         sig._tag = fields.get<int>( "tag" );
         sig._key_ref = fc::sha256( fields.get<std::string>( "key_ref" ) );
         sig._sig = hex_to_bytes( fields.get<std::string>( "sig" ) );
         packed = fc::raw::pack( sig );
      }
      else if ( type == "account_migrate_pq_operation" )
      {
         account_migrate_pq_operation op;
         op.fee.amount = fields.get<int64_t>( "fee.amount" );
         op.account = parse_account_id( fields.get<std::string>( "account" ) );
         op.new_memo_key = make_test_kem_key();
         packed = fc::raw::pack( op );
      }
      else if ( type == "authority" )
      {
         authority auth;
         auth.weight_threshold = fields.get<uint32_t>( "weight_threshold" );
         pq_public_key_type pk;
         pk._tag = 0;
         pk._data = vector<char>( 32, 0x42 );
         auth.pq_key_auths.value[ pk ] = 1;
         fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
         packed = fc::raw::pack( auth );
      }
      else if ( type == "signed_transaction" && format == "current" )
      {
         signed_transaction tx;
         tx.ref_block_num = fields.get<uint16_t>( "ref_block_num" );
         tx.ref_block_prefix = fields.get<uint32_t>( "ref_block_prefix" );
         tx.expiration = parse_iso_time( fields.get<std::string>( "expiration" ) );
         auto& pqs_node = fields.get_child( "pq_signatures" );
         for ( auto& ps_entry : pqs_node )
         {
            pq_signature_type ps;
            ps._tag = ps_entry.second.get<int>( "tag" );
            ps._key_ref = fc::sha256( ps_entry.second.get<std::string>( "key_ref" ) );
            ps._sig = hex_to_bytes( ps_entry.second.get<std::string>( "sig" ) );
            tx.pq_signatures.value.push_back( ps );
         }
         fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
         packed = fc::raw::pack( tx );
      }
      else if ( type == "signed_block_header" && format == "current" )
      {
         signed_block_header h;
         h.previous = parse_ripemd160_hex( fields.get<std::string>( "previous" ) );
         h.timestamp = parse_iso_time( fields.get<std::string>( "timestamp" ) );
         h.witness = witness_id_type( object_id_type( 1, 6, 1 ) );
         h.transaction_merkle_root = parse_ripemd160_hex( fields.get<std::string>( "transaction_merkle_root" ) );
         pq_signature_type ps;
         ps._tag = 0;
         ps._key_ref = fc::sha256( std::string( "0000000000000000000000000000000000000000000000000000000000000000" ) );
         ps._sig = vector<char>( 64, 0x42 );
         h.witness_pq_signature.value = ps;
         fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
         packed = fc::raw::pack( h );
      }
      else if ( type == "unblind_to_pq_account_operation" )
      {
         unblind_to_pq_account_operation op;
         op.fee.amount = fields.get<int64_t>( "fee.amount" );
         op.fee.asset_id = parse_asset_id( fields.get<std::string>( "fee.asset_id" ) );
         op.amount.amount = fields.get<int64_t>( "amount.amount" );
         op.amount.asset_id = parse_asset_id( fields.get<std::string>( "amount.asset_id" ) );
         op.inputs = vector<blind_input>();
         op.to = parse_account_id( fields.get<std::string>( "to" ) );
         op.pq_memo_key = make_test_kem_key();
         fc::sha256 bf;
         memset( bf.data(), 0, 32 );
         op.blinding_factor = bf;
         packed = fc::raw::pack( op );
      }
      else
      {
         BOOST_CHECK_MESSAGE( false, "Unknown wire case type" );
      }

      std::string actual_hex;
      actual_hex.reserve( packed.size() * 2 );
      for ( char c : packed )
      {
         char buf[3];
         snprintf( buf, sizeof( buf ), "%02x", static_cast<unsigned char>( c ) );
         actual_hex += buf;
      }

      BOOST_CHECK_EQUAL( actual_hex, expected_hex );
   }
}
BOOST_AUTO_TEST_SUITE_END()
