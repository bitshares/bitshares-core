/**
 * BSIP-145 / WP-C3 Task 3.3 - Canonical state hash tests
 *
 * Covers the object-level half of database::compute_state_hash() (BTS-PQ-1-A3
 * §4.6, PLAN I2):
 *   - object::pack_state() commits full object contents, not just the id,
 *     and is explicit about pq_format::current;
 *   - index iteration order (protocol space 1, then implementation space 2,
 *     type id ascending, object id ascending) is the canonical order;
 *   - the BSIP-145 exclusion table is applied to real objects;
 *   - the C++ serializer agrees with the independent Python serializer
 *     tooling/state_hash_reference.py on a fixed object dump (pinned vector,
 *     mirrored by `state_hash_reference.py --selftest`);
 *   - the object database persists in one canonical PQ format with a header
 *     tag, so a format mismatch is a loud error instead of silent corruption.
 *
 * The two AX-R10 cases that need a mainnet snapshot or a full replay
 * (two_serializers_agree_on_mainnet_snapshot, snapshot_plus_anchor_reaches_
 * full_replay_head) stay open in TODO.md: the first depends on the real
 * mainnet block log (RS-12-001), the second on full replay. They are not
 * disabled or faked here; the serializer agreement they depend on is tested
 * below on a fixed dump.
 */

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/block_summary_object.hpp>
#include <graphene/db/generic_index.hpp>
#include <graphene/db/object_database.hpp>
#include <graphene/db/simple_index.hpp>
#include "../common/database_fixture.hpp"

#include <fc/crypto/sha256.hpp>
#include <fc/filesystem.hpp>
#include <fc/io/raw.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <vector>

using namespace graphene::chain;
using namespace graphene::db;

namespace {

/// One object as the state hash sees it: identity plus the full serialized contents.
struct state_entry
{
   uint8_t           space_id = 0;
   uint8_t           type_id = 0;
   uint64_t          object_id = 0;
   std::vector<char> packed_bytes;
};

/// BSIP-145 exclusion table, mirrored by tooling/state_hash_reference.py.
bool is_excluded_type( uint8_t space_id, uint8_t type_id )
{
   return ( space_id == 1 && type_id == 11 ) ||  // operation_history
          ( space_id == 2 && type_id == 7 )  ||  // transaction_history
          ( space_id == 2 && type_id == 8 )  ||  // block_summary
          ( space_id == 2 && type_id == 9 );     // account_history
}

/**
 * Independent serialization of the state hash: filter, sort by
 * (space, type, object id), concatenate the packed objects, bind the chain id.
 * This deliberately does not call database::compute_state_hash(); it is the
 * same algorithm the Python reference implements, so the pinned vector below
 * checks both languages against one expected digest.
 */
fc::sha256 reference_state_hash( const fc::sha256& chain_id, std::vector<state_entry> objects )
{
   objects.erase( std::remove_if( objects.begin(), objects.end(),
                                  []( const state_entry& e ) {
                                     return is_excluded_type( e.space_id, e.type_id );
                                  } ),
                  objects.end() );
   std::sort( objects.begin(), objects.end(), []( const state_entry& a, const state_entry& b ) {
      return std::tie( a.space_id, a.type_id, a.object_id )
           < std::tie( b.space_id, b.type_id, b.object_id );
   } );

   fc::sha256::encoder enc;
   for( const auto& e : objects )
      enc.write( e.packed_bytes.data(), static_cast<uint32_t>( e.packed_bytes.size() ) );
   fc::raw::pack( enc, chain_id );
   return enc.result();
}

/// Hash of one object's I2 state packing.
fc::sha256 pack_state_hash( const object& obj )
{
   fc::sha256::encoder enc;
   obj.pack_state( enc );
   return enc.result();
}

std::vector<char> from_hex( const std::string& hex )
{
   BOOST_REQUIRE_EQUAL( hex.size() % 2, 0u );
   std::vector<char> out;
   out.reserve( hex.size() / 2 );
   for( size_t i = 0; i < hex.size(); i += 2 )
      out.push_back( static_cast<char>( std::stoi( hex.substr( i, 2 ), nullptr, 16 ) ) );
   return out;
}

std::vector<char> read_file( const fc::path& path )
{
   std::ifstream in( path.generic_string(), std::ios::binary );
   BOOST_REQUIRE( in );
   return std::vector<char>( std::istreambuf_iterator<char>( in ), std::istreambuf_iterator<char>() );
}

void write_file( const fc::path& path, const std::vector<char>& bytes )
{
   std::ofstream out( path.generic_string(), std::ios::binary | std::ios::trunc );
   BOOST_REQUIRE( out );
   out.write( bytes.data(), static_cast<std::streamsize>( bytes.size() ) );
}

void mutate_state( database_fixture& fixture )
{
   static int counter = 0;
   std::string name = "testuser" + std::to_string( ++counter );
   auto new_key = fixture.generate_private_key( "test_key" ).get_public_key();
   fixture.create_account( name, new_key );
}

} // namespace

BOOST_AUTO_TEST_SUITE( state_hash_tests )

// ---------------------------------------------------------------------------
// R14-03: pack_state commits object contents
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pack_state_serializes_object_contents )
{
   database_fixture fixture;
   const account_object& acct = fixture.create_account(
      "packstate", fixture.generate_private_key( "packstate" ).get_public_key() );

   // The id-only view: what FC_REFLECT(graphene::db::object, (id)) writes when
   // the object is packed through the base class.
   const std::vector<char> id_only = fc::raw::pack( static_cast<const object&>( acct ) );

   // Full contents under the canonical format.
   std::vector<char> full;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
      full = fc::raw::pack( acct );
   }

   const fc::sha256 state_hash = pack_state_hash( acct );
   BOOST_CHECK( state_hash == fc::sha256::hash( full.data(), static_cast<uint32_t>( full.size() ) ) );
   BOOST_CHECK( state_hash != fc::sha256::hash( id_only.data(), static_cast<uint32_t>( id_only.size() ) ) );

   // A content change that keeps the id must change the commitment.
   account_object copy = acct;
   copy.options.commitment_mode.value = 7;
   BOOST_CHECK( pack_state_hash( copy ) != state_hash );
}

BOOST_AUTO_TEST_CASE( pack_state_is_format_explicit )
{
   database_fixture fixture;
   const account_object& acct = fixture.create_account(
      "formatexplicit", fixture.generate_private_key( "formatexplicit" ).get_public_key() );

   const fc::sha256 hash_ambient = pack_state_hash( acct );

   fc::sha256 hash_under_legacy;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::legacy );
      hash_under_legacy = pack_state_hash( acct );
   }
   // pack_state must ignore the ambient format and always commit the full state.
   BOOST_CHECK( hash_ambient == hash_under_legacy );

   // The two formats really do differ for this object, so the equality above
   // is meaningful: a pack_state that forgot its own scope would fail it.
   std::vector<char> legacy_view;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::legacy );
      legacy_view = fc::raw::pack( acct );
   }
   std::vector<char> current_view;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
      current_view = fc::raw::pack( acct );
   }
   BOOST_CHECK( legacy_view != current_view );
   BOOST_CHECK( hash_ambient == fc::sha256::hash( current_view.data(),
                                                 static_cast<uint32_t>( current_view.size() ) ) );
}

// ---------------------------------------------------------------------------
// R14-03 / R14-11: pack_state commits real object contents
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pack_state_commits_real_object_contents )
{
   database_fixture fixture;
   auto& db = fixture.db;
   mutate_state( fixture );
   mutate_state( fixture );

   size_t checked_objects = 0;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
      db.get_index_type< account_index >().inspect_all_objects( [&]( const object& obj ) {
         const std::vector<char> full = obj.pack();
         BOOST_CHECK( pack_state_hash( obj )
                      == fc::sha256::hash( full.data(), static_cast<uint32_t>( full.size() ) ) );
         // The id-only view must be strictly poorer than the full contents.
         const std::vector<char> id_only = fc::raw::pack( static_cast<const object&>( obj ) );
         BOOST_CHECK( full != id_only );
         ++checked_objects;
      } );
   }
   BOOST_CHECK( checked_objects > 1 );
}

// ---------------------------------------------------------------------------
// R14-03 / R14-11: canonical iteration order and reference algorithm
// ---------------------------------------------------------------------------
namespace {
/// Exposes the protected index traversal so the canonical order can be checked.
struct test_object_database : object_database
{
   using object_database::for_each_index;
};
} // namespace

BOOST_AUTO_TEST_CASE( state_hash_reference_iterates_canonically )
{
   test_object_database odb;
   odb.add_index< primary_index< account_index > >();
   odb.add_index< primary_index< asset_index > >();
   odb.add_index< primary_index< simple_index< block_summary_object > > >();

   // Created in an order that is NOT (space, type, id) sorted.
   odb.create<block_summary_object>( []( block_summary_object& obj ) { obj.block_id = block_id_type(); } );
   odb.create<asset_object>( []( asset_object& obj ) { obj.symbol = "G05"; } );
   odb.create<account_object>( []( account_object& obj ) { obj.name = "zeta"; } );
   odb.create<account_object>( []( account_object& obj ) { obj.name = "alpha"; } );

   std::vector<state_entry> entries;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
      odb.for_each_index( [&]( uint8_t space_id, uint8_t type_id, const graphene::db::index& idx ) {
         idx.inspect_all_objects( [&]( const object& obj ) {
            entries.push_back( state_entry{ space_id, type_id, obj.id.instance(), obj.pack() } );
         } );
      } );
   }
   BOOST_REQUIRE_EQUAL( entries.size(), 4u );

   // Protocol space first, then implementation space; type id, then object id.
   for( size_t i = 1; i < entries.size(); ++i )
   {
      BOOST_CHECK( std::tie( entries[i - 1].space_id, entries[i - 1].type_id, entries[i - 1].object_id )
                 < std::tie( entries[i].space_id, entries[i].type_id, entries[i].object_id ) );
   }

   const fc::sha256 chain_id = fc::sha256::hash( std::string( "g05-canonical-order" ) );
   const fc::sha256 canonical = reference_state_hash( chain_id, entries );

   // Input order does not matter, contents and chain id do.
   std::vector<state_entry> reversed( entries.rbegin(), entries.rend() );
   BOOST_CHECK( reference_state_hash( chain_id, reversed ) == canonical );

   std::vector<state_entry> mutated = entries;
   mutated.front().packed_bytes.push_back( 'x' );
   BOOST_CHECK( reference_state_hash( chain_id, mutated ) != canonical );
   BOOST_CHECK( reference_state_hash( fc::sha256::hash( std::string( "other-chain" ) ), entries )
                != canonical );
}

// ---------------------------------------------------------------------------
// R14-03 / R14-11: exclusion table applies to real objects
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( state_hash_excludes_transient_objects )
{
   database_fixture fixture;
   auto& db = fixture.db;
   mutate_state( fixture );

   const fc::sha256 before = db.compute_state_hash();

   // Create a real 2.8 object (block_summary is in the exclusion table and its
   // index is registered by core, unlike the plugin-owned 1.11 index).
   const block_summary_object& summary = db.create<block_summary_object>(
      []( block_summary_object& obj ) { obj.block_id = block_id_type(); } );
   BOOST_CHECK( db.find_object( summary.id ) != nullptr );

   // An excluded object must not move the state anchor.
   BOOST_CHECK( db.compute_state_hash() == before );
}

// ---------------------------------------------------------------------------
// R14-03 / R14-11: C++ and Python serializers agree on a fixed dump
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( two_serializers_agree_on_fixed_object_dump )
{
   // Pinned vector, mirrored by `python3 tooling/state_hash_reference.py
   // --selftest`. Regenerate both pins together if the algorithm changes.
   const fc::sha256 chain_id(
      "4018d7844c78f6a6c41c6a552b898022310fc5dec06da467ee7905a8dad512c8" );
   const fc::sha256 expected(
      "3ee6863cde857e4a92191e680a5dd6687d14bf71279a41a6cc132f932a2d80ec" );

   // Deliberately unsorted: canonical order is imposed by the algorithm.
   std::vector<state_entry> dump{
      { 2, 1, 1, from_hex( "deadbeef" ) },
      { 1, 2, 5, from_hex( "0102030405060708" ) },
      { 1, 11, 7, from_hex( "aa" ) },           // operation_history: excluded
      { 1, 3, 3, from_hex( "0a0b0c0d0e0f" ) },
      { 2, 8, 99, from_hex( "cafebabe" ) },     // block_summary: excluded
   };

   BOOST_CHECK( reference_state_hash( chain_id, dump ) == expected );

   // Ordering of the input must not matter.
   std::vector<state_entry> reversed( dump.rbegin(), dump.rend() );
   BOOST_CHECK( reference_state_hash( chain_id, reversed ) == expected );

   // Excluded types must not contribute.
   std::vector<state_entry> without_excluded;
   for( const auto& entry : dump )
      if( !is_excluded_type( entry.space_id, entry.type_id ) )
         without_excluded.push_back( entry );
   BOOST_CHECK( reference_state_hash( chain_id, without_excluded ) == expected );

   // The chain id is the domain separator.
   BOOST_CHECK( reference_state_hash( fc::sha256( std::string( 64, '0' ) ), dump ) != expected );

   // A single content byte must change the digest.
   std::vector<state_entry> mutated = dump;
   mutated.front().packed_bytes.back() ^= 0x01;
   BOOST_CHECK( reference_state_hash( chain_id, mutated ) != expected );
}

// ---------------------------------------------------------------------------
// R14-07: object database persistence is keyed on the serialization format
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( object_db_persistence_is_format_keyed )
{
   using account_primary_index = primary_index< account_index >;

   const fc::sha256 chain_id(
      "4018d7844c78f6a6c41c6a552b898022310fc5dec06da467ee7905a8dad512c8" );
   fc::temp_directory dir;
   const fc::path file = dir.path() / "object_database"
                         / fc::to_string( account_object::space_id )
                         / fc::to_string( account_object::type_id );
   fc::create_directories( file.parent_path() );

   auto index_dump_hash = [&]( const graphene::db::index& idx ) {
      std::vector<state_entry> entries;
      {
         fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
         idx.inspect_all_objects( [&]( const object& obj ) {
            entries.push_back( state_entry{ account_object::space_id, account_object::type_id,
                                            obj.id.instance(), obj.pack() } );
         } );
      }
      return reference_state_hash( chain_id, entries );
   };

   object_database odb;
   auto* idx = odb.add_index< account_primary_index >();
   const account_object& created = odb.create<account_object>( []( account_object& obj ) {
      obj.name = "persisted";
      obj.options.commitment_mode.value = 3;
   } );
   const object_id_type created_id = created.id;
   const fc::sha256 hash_before = index_dump_hash( *idx );

   idx->save( file );

   // Round trip under the canonical format preserves PQ-gated fields and the
   // state anchor computed from them.
   object_database odb_loaded;
   auto* idx_loaded = odb_loaded.add_index< account_primary_index >();
   idx_loaded->open( file );
   const object* found = idx_loaded->find( created_id );
   BOOST_REQUIRE( found != nullptr );
   const auto& loaded = static_cast<const account_object&>( *found );
   BOOST_CHECK_EQUAL( loaded.name, "persisted" );
   BOOST_CHECK_EQUAL( static_cast<int>( loaded.options.commitment_mode.value ), 3 );
   BOOST_CHECK( index_dump_hash( *idx_loaded ) == hash_before );

   // The header records the canonical format right after next-id and version.
   std::vector<char> bytes = read_file( file );
   const size_t tag_offset = fc::raw::pack( idx->get_next_id() ).size()
                           + fc::raw::pack( idx->get_object_version() ).size();
   BOOST_REQUIRE( bytes.size() > tag_offset );
   BOOST_CHECK_EQUAL( static_cast<int>( static_cast<uint8_t>( bytes[tag_offset] ) ),
                      static_cast<int>( fc::raw::pq_format::current ) );

   // A legacy-tagged file must be rejected loudly, never decoded as garbage.
   bytes[tag_offset] = static_cast<char>( static_cast<uint8_t>( fc::raw::pq_format::legacy ) );
   write_file( file, bytes );

   object_database odb_mismatch;
   auto* idx_mismatch = odb_mismatch.add_index< account_primary_index >();
   bool threw = false;
   std::string message;
   try
   {
      idx_mismatch->open( file );
   }
   catch( const fc::exception& e )
   {
      threw = true;
      message = e.to_string();
   }
   BOOST_CHECK_MESSAGE( threw, "a legacy-tagged object DB must not load" );
   BOOST_CHECK_MESSAGE( message.find( "format mismatch" ) != std::string::npos,
                        "the error must name the format mismatch, got: " << message );

   // A pre-tag header (version 1.0, no format field) is rejected too.
   std::vector<char> old_header = fc::raw::pack( idx->get_next_id() );
   const std::vector<char> old_version = fc::raw::pack( fc::sha256::hash( std::string( "1.0" ) ) );
   old_header.insert( old_header.end(), old_version.begin(), old_version.end() );
   write_file( file, old_header );

   object_database odb_old;
   auto* idx_old = odb_old.add_index< account_primary_index >();
   BOOST_CHECK_THROW( idx_old->open( file ), fc::exception );

   // Persistence is canonical: saving and loading while the ambient format is
   // legacy still preserves PQ-gated fields.
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::legacy );

      object_database odb_legacy_writer;
      auto* idx_writer = odb_legacy_writer.add_index< account_primary_index >();
      odb_legacy_writer.create<account_object>( []( account_object& obj ) {
         obj.name = "ambient-legacy";
         obj.options.commitment_mode.value = 9;
      } );
      idx_writer->save( file );

      object_database odb_legacy_reader;
      auto* idx_reader = odb_legacy_reader.add_index< account_primary_index >();
      idx_reader->open( file );
      const object* reloaded = idx_reader->find(
         object_id_type( account_object::space_id, account_object::type_id, 0 ) );
      BOOST_REQUIRE( reloaded != nullptr );
      BOOST_CHECK_EQUAL(
         static_cast<int>( static_cast<const account_object&>( *reloaded ).options.commitment_mode.value ), 9 );
   }
}

// ---------------------------------------------------------------------------
// Baseline behaviour that must hold before and after the producer repair
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( state_hash_consistency_test )
{
   database_fixture fixture;
   auto& db = fixture.db;

   const fc::sha256 initial_hash = db.compute_state_hash();
   BOOST_CHECK( initial_hash != fc::sha256() );

   mutate_state( fixture );
   const fc::sha256 mutated_hash = db.compute_state_hash();
   BOOST_CHECK( mutated_hash != initial_hash );

   // Deterministic: same state, same hash.
   BOOST_CHECK( db.compute_state_hash() == mutated_hash );

   mutate_state( fixture );
   BOOST_CHECK( db.compute_state_hash() != mutated_hash );
}

BOOST_AUTO_TEST_CASE( state_hash_at_block_test )
{
   database_fixture fixture;
   auto& db = fixture.db;

   const fc::sha256 hash_at_head = db.compute_state_hash_for_block( db.head_block_num() );
   BOOST_CHECK( hash_at_head != fc::sha256() );

   for( int i = 0; i < 3; ++i )
   {
      mutate_state( fixture );
      fixture.generate_blocks( 1 );
   }

   const fc::sha256 new_hash_at_head = db.compute_state_hash_for_block( db.head_block_num() );
   const fc::sha256 earlier_hash_at_head = db.compute_state_hash_for_block( db.head_block_num() - 3 );
   BOOST_CHECK( new_hash_at_head != earlier_hash_at_head );
}

// ---------------------------------------------------------------------------
// GOV-12: benchmark compute_state_hash (O(total-state) perf quantification).
// Measures latency on fixture state after creating N accounts. Timing is a
// regression baseline printed via BOOST_TEST_MESSAGE, not a pass/fail
// threshold: the O(state) cost is real and mitigation (incremental/checkpoint
// hashing) is deferred to Fork 2.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( state_hash_benchmark )
{
   database_fixture fixture;
   auto& db = fixture.db;

   // Build a non-trivial fixture state: N accounts plus their keys/memos.
   const int account_count = 100;
   for( int i = 0; i < account_count; ++i )
   {
      std::string name = "bench" + std::to_string( i );
      fixture.create_account( name, fixture.generate_private_key( "bench" ).get_public_key() );
   }

   // Warm up (cold vs warm page effects do not change the measurement class).
   (void)db.compute_state_hash();

   const auto start = std::chrono::high_resolution_clock::now();
   const fc::sha256 hash = db.compute_state_hash();
   const auto end = std::chrono::high_resolution_clock::now();

   const int64_t microseconds =
      std::chrono::duration_cast<std::chrono::microseconds>( end - start ).count();

   BOOST_TEST_MESSAGE( "compute_state_hash on " << account_count
                      << " accounts: " << microseconds << " us (hash " << hash << ")" );
   BOOST_CHECK( hash != fc::sha256() );
   BOOST_CHECK_GE( microseconds, 0 );
}

BOOST_AUTO_TEST_SUITE_END()
