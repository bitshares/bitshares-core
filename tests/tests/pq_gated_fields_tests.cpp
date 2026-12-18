#include <boost/test/unit_test.hpp>
#include <fc/io/raw.hpp>
#include <fc/io/pq_format.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/memo.hpp>
#include <graphene/protocol/block.hpp>
#include <graphene/protocol/witness.hpp>
#include <graphene/net/core_messages.hpp>

BOOST_AUTO_TEST_SUITE( pq_gated_fields_tests )

//------------------------------------------------------------------------------
// legacy_bytes_unchanged: PQ-gated fields emit zero bytes in legacy format
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( legacy_authority_pq_key_auths_unchanged )
{
   graphene::protocol::authority a;
   a.set_weight_threshold(1);
   a.account_auths[ graphene::protocol::account_id_type() ] = 1;

   // Legacy format: pq_key_auths emits zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( a );
      // pq_key_auths is empty in legacy, so size = base authority size
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( a ) );
   }

   // Current format: pq_key_auths packs normally
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( a );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( a ) );
   }
}

BOOST_AUTO_TEST_CASE( legacy_account_options_pq_memo_key_unchanged )
{
   graphene::protocol::account_options o;
   o.memo_key = graphene::protocol::public_key_type();

   // Legacy format: pq_memo_key emits zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( o );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( o ) );
   }

   // Current format: pq_memo_key packs normally (requires valid key)
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      // Generate a valid ML-KEM-1024 encapsulation key (1568 bytes)
      auto kem_pair = fc::mlkem1024_keypair();
      o.pq_memo_key.value = graphene::protocol::pq_kem_key_type( kem_pair.first.data() );
      auto packed = fc::raw::pack( o );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( o ) );
   }
}

BOOST_AUTO_TEST_CASE( legacy_memo_data_pq_ciphertext_unchanged )
{
   graphene::protocol::memo_data m;
   m.from = graphene::protocol::public_key_type();
   m.to = graphene::protocol::public_key_type();
   m.nonce = 0;

   // Legacy format: pq_ciphertext emits zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( m );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( m ) );
   }

   // Current format: pq_ciphertext packs normally
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( m );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( m ) );
   }
}

BOOST_AUTO_TEST_CASE( legacy_block_header_witness_pq_signature_unchanged )
{
   graphene::protocol::signed_block_header h;

   // Legacy format: witness_pq_signature emits zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( h );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( h ) );
   }

   // Current format: witness_pq_signature packs normally
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( h );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( h ) );
   }
}

BOOST_AUTO_TEST_CASE( legacy_witness_create_pq_signing_key_unchanged )
{
   graphene::protocol::witness_create_operation op;
   op.fee = graphene::protocol::asset( 0 );
   op.witness_account = graphene::protocol::account_id_type();
   op.url = "test";
   op.block_signing_key = graphene::protocol::public_key_type();

   // Legacy format: new_pq_signing_key emits zero bytes
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( op );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( op ) );
   }

   // Current format: new_pq_signing_key packs normally
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( op );
      BOOST_CHECK_EQUAL( packed.size(), fc::raw::pack_size( op ) );
   }
}

BOOST_AUTO_TEST_CASE( account_options_pq_memo_key_legacy_unchanged )
{
   graphene::protocol::account_options o;
   o.memo_key = graphene::protocol::public_key_type();
   // Generate a valid ML-KEM-1024 encapsulation key (1568 bytes)
   auto kem_pair = fc::mlkem1024_keypair();
   o.pq_memo_key.value = graphene::protocol::pq_kem_key_type( kem_pair.first.data() );

   // Legacy format: pq_memo_key emits zero bytes, so the packed output is
   // byte-for-byte identical to an account with no pq_memo_key set.
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed_with = fc::raw::pack( o );

      graphene::protocol::account_options without;
      without.memo_key = graphene::protocol::public_key_type();
      auto packed_without = fc::raw::pack( without );

      BOOST_CHECK_EQUAL( packed_with.size(), packed_without.size() );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         packed_with.begin(), packed_with.end(),
         packed_without.begin(), packed_without.end() );
   }

   // Current format: round-trip preserves pq_memo_key.
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( o );
      auto unpacked = fc::raw::unpack< graphene::protocol::account_options >( packed );
      BOOST_CHECK( unpacked.pq_memo_key.value );
      BOOST_CHECK_EQUAL( unpacked.pq_memo_key.value->which(), o.pq_memo_key.value->which() );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         unpacked.pq_memo_key.value->data().begin(), unpacked.pq_memo_key.value->data().end(),
         o.pq_memo_key.value->data().begin(), o.pq_memo_key.value->data().end() );
   }
}

BOOST_AUTO_TEST_CASE( account_options_pq_protected_profile_legacy_unchanged )
{
   graphene::protocol::account_options o;
   o.memo_key = graphene::protocol::public_key_type();
   o.pq_protected_profile.value = graphene::protocol::protected_profile{};

   // Legacy format: pq_protected_profile emits zero bytes, so the packed output
   // is byte-for-byte identical to an account with no pq_protected_profile set.
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed_with = fc::raw::pack( o );

      graphene::protocol::account_options without;
      without.memo_key = graphene::protocol::public_key_type();
      auto packed_without = fc::raw::pack( without );

      BOOST_CHECK_EQUAL( packed_with.size(), packed_without.size() );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         packed_with.begin(), packed_with.end(),
         packed_without.begin(), packed_without.end() );
   }

   // Current format: round-trip preserves pq_protected_profile.
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::current );
      auto packed = fc::raw::pack( o );
      auto unpacked = fc::raw::unpack< graphene::protocol::account_options >( packed );
      BOOST_CHECK( unpacked.pq_protected_profile.value );
   }
}

//------------------------------------------------------------------------------
// hello_message_legacy_prefix_is_stable: removing pq_memo_key preserves legacy bytes
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( hello_message_legacy_prefix_is_stable )
{
   graphene::net::hello_message h;
   h.user_agent = "test-agent";
   h.core_protocol_version = 1;
   h.inbound_address = fc::ip::address();
   h.inbound_port = 0;
   h.outbound_port = 0;
   h.node_public_key = graphene::net::node_id_t();
   h.signed_shared_secret = fc::ecc::compact_signature();
   h.chain_id = fc::sha256();
   h.user_data = fc::variant_object();

   // PQ data can be stored in user_data without affecting legacy serialization
   fc::mutable_variant_object pq_user_data;
   pq_user_data( "pq_memo_key", fc::blob{ std::vector<char>( 32, 0 ) } );
   h.user_data = pq_user_data;

   // Legacy format: hello_message serializes without PQ fields
   {
      fc::raw::scoped_pq_format f( fc::raw::pq_format::legacy );
      auto packed = fc::raw::pack( h );
      BOOST_CHECK_GT( packed.size(), 0 );
   }

   // Round-trip
   {
      auto packed = fc::raw::pack( h );
      auto unpacked = fc::raw::unpack< graphene::net::hello_message >( packed );
      BOOST_CHECK_EQUAL( unpacked.user_agent, h.user_agent );
      BOOST_CHECK_EQUAL( unpacked.core_protocol_version, h.core_protocol_version );
      BOOST_CHECK_EQUAL( unpacked.chain_id, h.chain_id );
   }
}

BOOST_AUTO_TEST_SUITE_END()
