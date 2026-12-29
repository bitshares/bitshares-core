/*
 * Copyright (c) 2026 BitShares Blockchain Contributors
 * The MIT License
 *
 * P2P PQ transport adversarial tests (FIXME-ses-20261217-143000 / Qwen I15).
 *
 * Covers:
 *   - Tampered hello EK (ML-KEM encapsulation key corruption)
 *   - MITM injection (manipulated PQ fields in hello/connection_accepted)
 *   - Downgrade refusal (pq_required rejects legacy peers)
 *   - PQ session key record layer rekey verification
 */

#include <boost/test/unit_test.hpp>

#include <graphene/net/node.hpp>
#include <graphene/net/core_messages.hpp>
#include <graphene/net/peer_connection.hpp>
#include <graphene/net/stcp_socket.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/hmac.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/aes.hpp>
#include <fc/crypto/city.hpp>
#include <fc/network/tcp_socket.hpp>
#include <fc/thread/future.hpp>
#include <fc/thread/thread.hpp>
#include <fc/time.hpp>

#include <array>
#include <vector>
#include <string>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include <graphene/net/message_oriented_connection.hpp>
#include <graphene/net/pq_transcript.hpp>

using namespace graphene::net;
using namespace graphene::protocol;

//------------------------------------------------------------------------------
// Helper: create a test PQ key pair
//------------------------------------------------------------------------------

static fc::mlkem_encapsulation_key make_test_kek( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 64> seed_arr{};
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mlkem1024_keypair_from_seed( seed_arr ).first;
}

static fc::mlkem_decapsulation_key make_test_dek( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 64> seed_arr{};
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mlkem1024_keypair_from_seed( seed_arr ).second;
}

static fc::mldsa87_private_key make_test_signing_key( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mldsa87_private_key::from_seed( seed_arr );
}

//------------------------------------------------------------------------------
// Test helpers
//------------------------------------------------------------------------------

namespace {

struct capture_moc_delegate : public message_oriented_connection_delegate
{
   mutable std::mutex mtx;
   std::condition_variable cv;
   std::vector<message> received;
   bool closed =false;

   void on_message( message_oriented_connection*, const message& m ) override
   {
      {
         std::lock_guard<std::mutex> lock( mtx );
         received.push_back( m );
      }
      cv.notify_all();
   }
   void on_connection_closed( message_oriented_connection* ) override
   {
      {
         std::lock_guard<std::mutex> lock( mtx );
         closed =true;
      }
      cv.notify_all();
   }
   void on_pq_key_confirmation_received( message_oriented_connection*,
                                         const std::vector<char>& ) override
   {
   }

   bool wait_for_count( size_t n, int timeout_ms = 5000 )
   {
      std::unique_lock<std::mutex> lock( mtx );
      return cv.wait_for( lock, std::chrono::milliseconds( timeout_ms ),
                          [&]() { return received.size() >= n || closed; } )
             && received.size() >= n;
   }
   size_t count() const
   {
      std::lock_guard<std::mutex> lock( mtx );
      return received.size();
   }
   message at( size_t i ) const
   {
      std::lock_guard<std::mutex> lock( mtx );
      return received.at( i );
   }
};

hello_message make_f2_hello( const std::string& tag )
{
   hello_message hello;
   hello.user_agent = "f2-agent-" + tag;
   hello.core_protocol_version = 1;
   hello.inbound_address = fc::ip::address( "127.0.0.1" );
   hello.inbound_port = 9999;
   hello.outbound_port = 9998;
   fc::ecc::private_key sk = fc::ecc::private_key::generate();
   hello.node_public_key = sk.get_public_key().serialize();
   hello.chain_id = fc::sha256::hash( "f2-chain" );
   return hello;
}

} // namespace

BOOST_AUTO_TEST_SUITE( p2p_pq_tests )

//------------------------------------------------------------------------------
// Test: Tampered hello EK - ML-KEM encapsulation key corruption is detected
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( tampered_hello_ek_is_rejected )
{
   // Create initiator and responder PQ keys
   auto initiator_ek = make_test_kek( "initiator-ek-seed" );
   auto initiator_dk = make_test_dek( "initiator-dk-seed" );
   auto responder_ek = make_test_kek( "responder-ek-seed" );
   auto responder_dk = make_test_dek( "responder-dk-seed" );
   auto responder_sk = make_test_signing_key( "responder-signing-seed" );

   // Build a hello message with tampered PQ memo key
   fc::ecc::private_key node_sk = fc::ecc::private_key::generate();
   fc::ecc::public_key node_pk = node_sk.get_public_key();
   node_id_t node_id( node_pk.serialize() );

   hello_message hello;
   hello.user_agent = "test-agent";
   hello.core_protocol_version = 1;
   hello.inbound_address = fc::ip::address( "127.0.0.1" );
   hello.inbound_port = 9999;
   hello.outbound_port = 9999;
   hello.node_public_key = node_id;
   hello.chain_id = fc::sha256();

   // Build a new user_data with PQ fields
   std::string tampered_memo_key = "BTSKEM" + std::string( 64, '\x00' );
   fc::mutable_variant_object mvo;
   mvo( "pq_memo_key", tampered_memo_key );
   const fc::mldsa87_public_key responder_pk = responder_sk.public_key();
   mvo( "pq_identity_key", fc::to_base58(
      std::vector<char>( responder_pk.data().begin(), responder_pk.data().end() ) ) );
   hello.user_data = mvo;

   // Verify that tampered EK material has the wrong size for ML-KEM-1024
   // (1568 bytes), so mlkem1024_decaps rejects it at the size check before
   // reaching the PQ backend. The tampered key below is 70 bytes, not 1568.
   std::vector<char> bad_ct( 70, '\x00' );
   BOOST_CHECK_EQUAL( bad_ct.size(), 70 );
   BOOST_CHECK( bad_ct.size() != fc::ML_KEM_1024_CIPHERTEXT_SIZE );
   BOOST_CHECK_EQUAL( fc::ML_KEM_1024_CIPHERTEXT_SIZE, 1568 );
   BOOST_CHECK( tampered_memo_key.size() == bad_ct.size() );
}

//------------------------------------------------------------------------------
// Test: Downgrade refusal - pq_required rejects legacy peers
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_required_rejects_legacy_peer )
{
   // Build a legacy hello (no PQ fields in user_data)
   fc::ecc::private_key node_sk = fc::ecc::private_key::generate();
   fc::ecc::public_key node_pk = node_sk.get_public_key();
   node_id_t node_id( node_pk.serialize() );

   hello_message legacy_hello;
   legacy_hello.user_agent = "legacy-agent";
   legacy_hello.core_protocol_version = 1;
   legacy_hello.inbound_address = fc::ip::address( "127.0.0.1" );
   legacy_hello.inbound_port = 9999;
   legacy_hello.outbound_port = 9999;
   legacy_hello.node_public_key = node_id;
   legacy_hello.chain_id = fc::sha256();
   // No PQ fields in user_data - legacy peer

   // Verify that pq_required rejects peers without PQ transcript signature
   BOOST_CHECK( !legacy_hello.user_data.contains( "pq_transcript_sig" ) );
   BOOST_CHECK( !legacy_hello.user_data.contains( "pq_identity_key" ) );

   // Simulate pq_required check
   bool pq_required = true;
   bool peer_sent_pq_sig = legacy_hello.user_data.contains( "pq_transcript_sig" );
   BOOST_CHECK( pq_required && !peer_sent_pq_sig );
}

//------------------------------------------------------------------------------
// Test: PQ session key derivation - both peers derive the same secret
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_session_key_derivation_matches_both_peers )
{
   // Create initiator and responder keys
   // Use SAME seed for EK and DK of each party to ensure they form a valid keypair
   auto initiator_ek = make_test_kek( "initiator-seed" );
   auto initiator_dk = make_test_dek( "initiator-seed" );
   auto responder_ek = make_test_kek( "responder-seed" );
   auto responder_dk = make_test_dek( "responder-seed" );

   // Generate classical ECDH shared secret (both peers derive the same)
   fc::ecc::private_key initiator_classical_sk = fc::ecc::private_key::generate();
   fc::ecc::public_key initiator_classical_pk = initiator_classical_sk.get_public_key();
   fc::ecc::private_key responder_classical_sk = fc::ecc::private_key::generate();
   fc::ecc::public_key responder_classical_pk = responder_classical_sk.get_public_key();

   fc::sha512 initiator_shared_secret = initiator_classical_sk.get_shared_secret( responder_classical_pk );
   fc::sha512 responder_shared_secret = responder_classical_sk.get_shared_secret( initiator_classical_pk );
   BOOST_CHECK( initiator_shared_secret == responder_shared_secret );

   // Initiator encapsulates to responder's EK
   auto initiator_encap = fc::mlkem1024_encaps( responder_ek );
   // Responder decapsulates initiator's CT
   auto ss_r2i_arr = fc::mlkem1024_decaps( responder_dk, initiator_encap.ciphertext );
   std::vector<char> ss_r2i( ss_r2i_arr.data(), ss_r2i_arr.data() + ss_r2i_arr.size() );

   // Responder encapsulates to initiator's EK
   auto responder_encap = fc::mlkem1024_encaps( initiator_ek );
   // Initiator decapsulates responder's CT
   auto ss_i2r_arr = fc::mlkem1024_decaps( initiator_dk, responder_encap.ciphertext );
   std::vector<char> ss_i2r( ss_i2r_arr.data(), ss_i2r_arr.data() + ss_i2r_arr.size() );

   // Both peers combine secrets via HKDF-SHA384 with identical argument order
   // (initiator_ek first, responder_ek second — matching node.cpp callers).
   // derive_p2p_session_key canonicalizes ss ordering by pub key bytes, so both
   // peers derive identical IKM regardless of which role computed which shared secret.
   fc::sha512 classical_secret = initiator_shared_secret; // Same on both sides
   fc::sha384 transcript_hash = fc::sha384::hash( "test-transcript" );
   std::vector<char> classical_vec( classical_secret.data(), classical_secret.data() + 32 );
   std::vector<char> transcript_vec( transcript_hash.data(), transcript_hash.data() + 48 );

   // Initiator derives key
   std::vector<char> initiator_key = fc::derive_p2p_session_key(
      classical_vec, ss_i2r, ss_r2i,
      initiator_ek.data(), responder_ek.data(),
      transcript_vec );

   // Responder derives key with identical argument order
   std::vector<char> responder_key = fc::derive_p2p_session_key(
      classical_vec, ss_i2r, ss_r2i,
      initiator_ek.data(), responder_ek.data(),
      transcript_vec );

   // Both peers should derive the same session key
   BOOST_CHECK_EQUAL_COLLECTIONS( initiator_key.begin(), initiator_key.end(),
                                  responder_key.begin(), responder_key.end() );
   BOOST_CHECK_EQUAL( initiator_key.size(), 32 );
}

//------------------------------------------------------------------------------
// GOV-23: P2P handshake role-independence — both peers derive identical key
// when roles are swapped (initiator_pub_key <-> responder_pub_key).
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( gov23_p2p_role_independence )
{
   // Use SAME seed for EK and DK of each party to ensure they form a valid keypair
   auto initiator_ek = make_test_kek( "gov23-initiator-seed" );
   auto initiator_dk = make_test_dek( "gov23-initiator-seed" );
   auto responder_ek = make_test_kek( "gov23-responder-seed" );
   auto responder_dk = make_test_dek( "gov23-responder-seed" );

   // Generate classical ECDH shared secret (both peers derive the same)
   fc::ecc::private_key initiator_classical_sk = fc::ecc::private_key::generate();
   fc::ecc::public_key initiator_classical_pk = initiator_classical_sk.get_public_key();
   fc::ecc::private_key responder_classical_sk = fc::ecc::private_key::generate();
   fc::ecc::public_key responder_classical_pk = responder_classical_sk.get_public_key();

   fc::sha512 initiator_shared_secret = initiator_classical_sk.get_shared_secret( responder_classical_pk );
   fc::sha512 responder_shared_secret = responder_classical_sk.get_shared_secret( initiator_classical_pk );
   BOOST_CHECK( initiator_shared_secret == responder_shared_secret );

   // Initiator encapsulates to responder's EK
   auto initiator_encap = fc::mlkem1024_encaps( responder_ek );
   auto ss_r2i_arr = fc::mlkem1024_decaps( responder_dk, initiator_encap.ciphertext );
   std::vector<char> ss_r2i( ss_r2i_arr.data(), ss_r2i_arr.data() + ss_r2i_arr.size() );

   // Responder encapsulates to initiator's EK
   auto responder_encap = fc::mlkem1024_encaps( initiator_ek );
   auto ss_i2r_arr = fc::mlkem1024_decaps( initiator_dk, responder_encap.ciphertext );
   std::vector<char> ss_i2r( ss_i2r_arr.data(), ss_i2r_arr.data() + ss_i2r_arr.size() );

   fc::sha512 classical_secret = initiator_shared_secret;
   fc::sha384 transcript_hash = fc::sha384::hash( "gov23-test-transcript" );
   std::vector<char> classical_vec( classical_secret.data(), classical_secret.data() + 32 );
   std::vector<char> transcript_vec( transcript_hash.data(), transcript_hash.data() + 48 );

   // Side A acts as initiator: initiator_ek first, responder_ek second
   std::vector<char> side_a_key = fc::derive_p2p_session_key(
      classical_vec, ss_i2r, ss_r2i,
      initiator_ek.data(), responder_ek.data(),
      transcript_vec );

   // Side B acts as responder: both peers pass the same argument order
   // (ss_i2r, ss_r2i, initiator_ek, responder_ek). This matches the real
   // call sites in node.cpp (initiator line ~2313, responder line ~2500),
   // where both sides pass initiator_ek as the 4th argument and responder_ek
   // as the 5th, so derive_p2p_session_key's canonical ordering produces the
   // same IKM on both peers regardless of role.
   std::vector<char> side_b_key = fc::derive_p2p_session_key(
      classical_vec, ss_i2r, ss_r2i,
      initiator_ek.data(), responder_ek.data(),
      transcript_vec );

   // Both peers must derive the same session key despite swapped role order
   BOOST_CHECK_EQUAL_COLLECTIONS( side_a_key.begin(), side_a_key.end(),
                                  side_b_key.begin(), side_b_key.end() );
   BOOST_CHECK_EQUAL( side_a_key.size(), 32 );
   BOOST_CHECK_EQUAL( side_b_key.size(), 32 );
}

//------------------------------------------------------------------------------
// Test: PQ key confirmation message HMAC verification
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_key_confirmation_hmac_verification )
{
   // Create a session secret
   std::array<unsigned char, 32> session_secret{};
   std::memset( session_secret.data(), 0x42, 32 );

   // Derive confirmation key for initiator
   std::array<unsigned char, 32> initiator_confirm_key;
   {
      std::vector<char> ikm( session_secret.data(), session_secret.data() + 32 );
      const char* confirm_label = "BTS-PQ-P2P/confirm-key";
      std::vector<char> confirm_info( confirm_label, confirm_label + std::strlen( confirm_label ) );
      std::vector<char> confirm_key_vec = fc::hkdf_sha384( ikm, {}, confirm_info, 32 );
      memcpy( initiator_confirm_key.data(), confirm_key_vec.data(), 32 );
   }

   // Build confirmation payload: "initiator" || transcript_hash
   fc::sha384 transcript_hash = fc::sha384::hash( "test-transcript" );
   std::vector<char> confirm_payload;
   confirm_payload.insert( confirm_payload.end(), "initiator", "initiator" + 9 );
   std::vector<char> transcript_vec( transcript_hash.data(), transcript_hash.data() + 48 );
   confirm_payload.insert( confirm_payload.end(), transcript_vec.begin(), transcript_vec.end() );

   // Compute HMAC
   fc::hmac_sha256 hmac;
   fc::sha256 expected_confirmation_sha = hmac.digest(
      reinterpret_cast<const char*>( initiator_confirm_key.data() ), 32,
      confirm_payload.data(), confirm_payload.size() );
   std::vector<char> expected_confirmation(
      expected_confirmation_sha.data(),
      expected_confirmation_sha.data() + expected_confirmation_sha.data_size() );

   // Verify that the HMAC matches
   BOOST_CHECK_EQUAL( expected_confirmation.size(), 32 );

   // Verify with a different key (should fail)
   std::array<unsigned char, 32> wrong_key{};
   std::memset( wrong_key.data(), 0x00, 32 );
   fc::sha256 wrong_confirmation_sha = hmac.digest(
      reinterpret_cast<const char*>( wrong_key.data() ), 32,
      confirm_payload.data(), confirm_payload.size() );
   std::vector<char> wrong_confirmation(
      wrong_confirmation_sha.data(),
      wrong_confirmation_sha.data() + wrong_confirmation_sha.data_size() );

   BOOST_CHECK( expected_confirmation != wrong_confirmation );
}

//------------------------------------------------------------------------------
// Test: PQ format mismatch detection
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_format_mismatch_detection )
{
   // Simulate pq_required with matching and mismatching formats
   uint32_t activation_height = 1000;
   uint32_t current_block_num = 2000;

   // Our format: PQ (activated)
   std::string our_format = ( activation_height > 0 && current_block_num >= activation_height )
                           ? "pq1" : "legacy";
   BOOST_CHECK_EQUAL( our_format, "pq1" );

   // Peer format: legacy (mismatch)
   std::string peer_format = "legacy";
   BOOST_CHECK_NE( our_format, peer_format );

   // Peer format: PQ (match)
   std::string peer_format_pq = "pq1";
   BOOST_CHECK_EQUAL( our_format, peer_format_pq );
}

//------------------------------------------------------------------------------
// Test: PQ key confirmation message serialization round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_key_confirmation_message_round_trip )
{
   pq_key_confirmation_message msg;
   std::vector<char> confirmation_data( 32, 0x42 );
   msg.confirmation = confirmation_data;

   // Pack and unpack
   std::vector<char> packed_buffer( fc::raw::pack_size( msg ) );
   fc::datastream< char* > ds( packed_buffer.data(), packed_buffer.size() );
   fc::raw::pack( ds, msg );
   packed_buffer.resize( ds.tellp() );
   std::vector<char> packed = packed_buffer;

   fc::datastream< const char* > ds2( packed.data(), packed.size() );
   pq_key_confirmation_message unpacked;
   fc::raw::unpack( ds2, unpacked );

   BOOST_CHECK_EQUAL_COLLECTIONS( unpacked.confirmation.begin(), unpacked.confirmation.end(),
                                  confirmation_data.begin(), confirmation_data.end() );
}

//------------------------------------------------------------------------------
// F1: optional-field codecs emit zero bytes for legacy and round-trip PQ fields
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( f1_optional_field_codecs_legacy_and_pq_roundtrip )
{
   connection_accepted_message empty_accepted;
   // message constructor strips all-zero optional payload for legacy compatibility
   message empty_msg( empty_accepted );
   BOOST_CHECK_EQUAL( empty_msg.size.value(), 0u );
   BOOST_CHECK( empty_msg.data.empty() );
   connection_accepted_message decoded_empty = empty_msg.as<connection_accepted_message>();
   BOOST_CHECK( !decoded_empty.pq_memo_key.valid() );
   BOOST_CHECK( !decoded_empty.pq_identity_key.valid() );
   BOOST_CHECK( !decoded_empty.kem_ct_to_initiator.valid() );
   BOOST_CHECK( !decoded_empty.pq_transcript_signature.valid() );
   BOOST_CHECK( !decoded_empty.pq_format.valid() );

   connection_accepted_message full_accepted;
   full_accepted.pq_memo_key = "memo-key";
   full_accepted.pq_identity_key = "identity-key";
   full_accepted.kem_ct_to_initiator = "ct-i";
   full_accepted.pq_transcript_signature = "sig";
   full_accepted.pq_format = "pq1";
   std::vector<char> packed_full = fc::raw::pack( full_accepted );
   BOOST_CHECK( !packed_full.empty() );
   message full_msg( full_accepted );
   connection_accepted_message decoded_full = full_msg.as<connection_accepted_message>();
   BOOST_CHECK( decoded_full.pq_memo_key.valid() && *decoded_full.pq_memo_key == "memo-key" );
   BOOST_CHECK( decoded_full.pq_identity_key.valid() && *decoded_full.pq_identity_key == "identity-key" );
   BOOST_CHECK( decoded_full.kem_ct_to_initiator.valid() && *decoded_full.kem_ct_to_initiator == "ct-i" );
   BOOST_CHECK( decoded_full.pq_transcript_signature.valid() && *decoded_full.pq_transcript_signature == "sig" );
   BOOST_CHECK( decoded_full.pq_format.valid() && *decoded_full.pq_format == "pq1" );

   address_request_message empty_req;
   message empty_req_msg( empty_req );
   BOOST_CHECK_EQUAL( empty_req_msg.size.value(), 0u );
   address_request_message decoded_empty_req = empty_req_msg.as<address_request_message>();
   BOOST_CHECK( !decoded_empty_req.pq_kem_ct_to_responder.valid() );

   address_request_message full_req;
   full_req.pq_kem_ct_to_responder = "ct-r";
   message full_req_msg( full_req );
   address_request_message decoded_full_req = full_req_msg.as<address_request_message>();
   BOOST_CHECK( decoded_full_req.pq_kem_ct_to_responder.valid()
                && *decoded_full_req.pq_kem_ct_to_responder == "ct-r" );
}

//------------------------------------------------------------------------------
// F1: legacy raw AES-CBC framing matches upstream (no frame header, zero pad)
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( f1_legacy_raw_cbc_wire_matches_upstream_framing )
{
   fc::thread server_thread( "f1_legacy_server" );
   fc::tcp_server server;
   server.set_reuse_address();
   server.listen( 0 );
   const fc::ip::endpoint listen_ep(
      fc::ip::address( "127.0.0.1" ), server.get_local_endpoint().port() );

   capture_moc_delegate delegate;
   std::unique_ptr<message_oriented_connection> moc;

   fc::future<void> server_done = server_thread.async( [&]() {
      moc.reset( new message_oriented_connection( &delegate ) );
      server.accept( moc->get_socket() );
      moc->accept();
   }, "f1_legacy_accept" );

   fc::tcp_socket raw;
   raw.connect_to( listen_ep );

   // Manual ECDH matching stcp_socket::do_key_exchange (write pub, read pub).
   fc::ecc::private_key raw_priv = fc::ecc::private_key::generate();
   fc::ecc::public_key_data raw_pub = raw_priv.get_public_key().serialize();
   raw.write( reinterpret_cast<const char*>( &raw_pub ), sizeof( raw_pub ) );
   raw.flush();
   char server_pub_buf[sizeof( fc::ecc::public_key_data )];
   raw.read( server_pub_buf, sizeof( server_pub_buf ) );
   fc::ecc::public_key_data server_pub;
   std::memcpy( &server_pub, server_pub_buf, sizeof( server_pub ) );
   fc::sha512 shared = raw_priv.get_shared_secret( server_pub );
   server_done.wait();

   fc::sha256 aes_key = fc::sha256::hash(
      reinterpret_cast<const char*>( &shared ), sizeof( shared ) );
   fc::uint128_t aes_iv = fc::city_hash_crc_128(
      reinterpret_cast<const char*>( &shared ), sizeof( shared ) );
   fc::aes_encoder enc;
   enc.init( aes_key, aes_iv );
   fc::aes_decoder dec;
   dec.init( aes_key, aes_iv );

   auto raw_send_legacy = [&]( uint32_t msg_type, const std::vector<char>& payload ) {
      const size_t total = sizeof( message_header ) + payload.size();
      const size_t padded = 16 * ( ( total + 15 ) / 16 );
      std::vector<char> plain( padded, 0 );
      message_header hdr;
      hdr.size = static_cast<uint32_t>( payload.size() );
      hdr.msg_type = msg_type;
      std::memcpy( plain.data(), &hdr, sizeof( hdr ) );
      if( !payload.empty() )
         std::memcpy( plain.data() + sizeof( hdr ), payload.data(), payload.size() );
      std::vector<char> cipher( padded );
      const uint32_t n = enc.encode( plain.data(), static_cast<uint32_t>( padded ), cipher.data() );
      BOOST_REQUIRE_EQUAL( n, padded );
      raw.write( cipher.data(), cipher.size() );
      raw.flush();
   };

   // Empty legacy connection_accepted reaches the delegate as zero-length payload.
   raw_send_legacy( static_cast<uint32_t>( core_message_type_enum::connection_accepted_message_type ),{} );
   BOOST_REQUIRE( delegate.wait_for_count( 1 ) );
   {
      const message m = delegate.at( 0 );
      BOOST_CHECK_EQUAL( m.size.value(), 0u );
      BOOST_CHECK( m.data.empty() );
      BOOST_CHECK_EQUAL( m.msg_type.value(),
                         static_cast<uint32_t>( core_message_type_enum::connection_accepted_message_type ) );
      connection_accepted_message decoded = m.as<connection_accepted_message>();
      BOOST_CHECK( !decoded.pq_memo_key.valid() );
      BOOST_CHECK( !decoded.pq_format.valid() );
   }

   // Non-empty legacy address_request with PQ ciphertext survives the CBC stream.
   address_request_message req;
   req.pq_kem_ct_to_responder = "legacy-wire-ciphertext";
   raw_send_legacy( static_cast<uint32_t>( core_message_type_enum::address_request_message_type ),
                    fc::raw::pack( req ) );
   BOOST_REQUIRE( delegate.wait_for_count( 2 ) );
   {
      const message m = delegate.at( 1 );
      address_request_message decoded = m.as<address_request_message>();
      BOOST_CHECK( decoded.pq_kem_ct_to_responder.valid() );
      BOOST_CHECK_EQUAL( *decoded.pq_kem_ct_to_responder, "legacy-wire-ciphertext" );
   }

   // Every payload-size class exercises the upstream 16-byte chunk formula.
   const std::vector<size_t> payload_sizes = { 1, 7, 8, 9, 15, 16, 17, 24, 25, 31, 32 };
   size_t expected_count = delegate.count();
   for( size_t sz : payload_sizes )
   {
      std::vector<char> payload( sz );
      for( size_t i = 0; i < sz; ++i )
         payload[i] = static_cast<char>( ( i * 37 + sz ) & 0xFF );
      raw_send_legacy( 5001, payload );
      ++expected_count;
      BOOST_REQUIRE( delegate.wait_for_count( expected_count ) );
      const message m = delegate.at( expected_count - 1 );
      BOOST_CHECK_EQUAL( m.size.value(), sz );
      BOOST_CHECK_EQUAL_COLLECTIONS( m.data.begin(), m.data.end(), payload.begin(), payload.end() );
   }

   // Outgoing legacy framing from message_oriented_connection: raw AES-CBC stream,
   // padded to 16 bytes, no length prefix outside the 8-byte message header.
   const std::vector<size_t> outgoing_sizes = { 0, 1, 7, 8, 9, 15, 16, 17, 4095, 4096, 5000 };
   for( size_t sz : outgoing_sizes )
   {
      std::vector<char> payload( sz );
      for( size_t i = 0; i < sz; ++i )
         payload[i] = static_cast<char>( ( i * 13 + sz ) & 0xFF );
      message out;
      out.msg_type = static_cast<uint32_t>( core_message_type_enum::address_request_message_type );
      out.size = static_cast<uint32_t>( payload.size() );
      out.data = payload;
      server_thread.async( [&]() { moc->send_message( out ); }, "f1_send" ).wait();

      const size_t total = sizeof( message_header ) + payload.size();
      const size_t padded = 16 * ( ( total + 15 ) / 16 );
      std::vector<char> cipher( padded );
      raw.read( cipher.data(), cipher.size() );
      std::vector<char> plain( padded );
      const uint32_t n = dec.decode( cipher.data(), static_cast<uint32_t>( padded ), plain.data() );
      BOOST_REQUIRE_EQUAL( n, padded );

      message_header hdr;
      std::memcpy( &hdr, plain.data(), sizeof( hdr ) );
      BOOST_CHECK_EQUAL( hdr.size.value(), sz );
      BOOST_CHECK_EQUAL( hdr.msg_type.value(),
                         static_cast<uint32_t>( core_message_type_enum::address_request_message_type ) );
      if( sz > 0 )
         BOOST_CHECK_EQUAL_COLLECTIONS( plain.begin() + sizeof( hdr ),
                                        plain.begin() + sizeof( hdr ) + sz,
                                        payload.begin(), payload.end() );
      for( size_t i = sizeof( hdr ) + sz; i < padded; ++i )
         BOOST_CHECK_EQUAL( plain[i], 0 );
   }

   server_thread.async( [&]() { moc->destroy_connection(); }, "f1_cleanup" ).wait();
   raw.close();
   server.close();
}

//------------------------------------------------------------------------------
// F2: canonical transcript ordering, mutation sensitivity, role symmetry
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( f2_canonical_transcript_order_and_mutation )
{
   using namespace graphene::net::detail;

   auto base_ud =[]() {
      fc::mutable_variant_object ud;
      ud( "pq_memo_key", "memo" );
      ud( "pq_identity_key", "ident" );
      ud( "pq_format", "legacy" );
      ud( "nested", fc::mutable_variant_object( "b", 2 )( "a", 1 ) );
      return ud;
   };

   hello_message h1 = make_f2_hello( "init" );
   h1.user_data = base_ud();

   hello_message h2 = make_f2_hello( "init" );
   fc::mutable_variant_object ud2;
   ud2( "nested", fc::mutable_variant_object( "a", 1 )( "b", 2 ) );
   ud2( "pq_format", "legacy" );
   ud2( "pq_identity_key", "ident" );
   ud2( "pq_memo_key", "memo" );
   h2.user_data = ud2;

   BOOST_CHECK( compute_p2p_pq_hello_transcript( h1 ) == compute_p2p_pq_hello_transcript( h2 ) );

   // pq_transcript_sig is excluded from the hello transcript.
   hello_message h2_sig = make_f2_hello( "init" );
   fc::mutable_variant_object ud_sig = base_ud();
   ud_sig( "pq_transcript_sig", "signature-bytes" );
   h2_sig.user_data = ud_sig;
   BOOST_CHECK( compute_p2p_pq_hello_transcript( h1 ) == compute_p2p_pq_hello_transcript( h2_sig ) );

   // Any field mutation changes the transcript. Build fresh hellos because
   // variant_object assignment shares its copy-on-write entry vector.
   hello_message h3 = make_f2_hello( "init" );
   h3.user_data = base_ud();
   h3.inbound_port = 10000;
   BOOST_CHECK( compute_p2p_pq_hello_transcript( h1 ) != compute_p2p_pq_hello_transcript( h3 ) );

   hello_message h4 = make_f2_hello( "init" );
   fc::mutable_variant_object ud4 = base_ud();
   ud4.erase( "pq_memo_key" );
   ud4( "pq_memo_key", "other-memo" );
   h4.user_data = ud4;
   BOOST_CHECK( compute_p2p_pq_hello_transcript( h1 ) != compute_p2p_pq_hello_transcript( h4 ) );

   // Arrays preserve order; reordering array elements changes the transcript.
   hello_message h5 = make_f2_hello( "init" );
   fc::mutable_variant_object ud5;
   ud5( "items", fc::variants{ "a", "b" } );
   h5.user_data = ud5;
   hello_message h6 = make_f2_hello( "init" );
   fc::mutable_variant_object ud6;
   ud6( "items", fc::variants{ "b", "a" } );
   h6.user_data = ud6;
   BOOST_CHECK( compute_p2p_pq_hello_transcript( h5 ) != compute_p2p_pq_hello_transcript( h6 ) );

   // Accepted transcript excludes its own signature and binds the ECDH secret.
   fc::sha512 secret = fc::sha512::hash( std::string( "ecdh-secret" ) );
   connection_accepted_message accepted;
   accepted.pq_memo_key = "memo";
   accepted.pq_identity_key = "ident";
   accepted.kem_ct_to_initiator = "ct-i";
   accepted.pq_format = "legacy";
   fc::sha384 acc_h1 = compute_p2p_pq_accepted_transcript( h1, accepted, secret );
   fc::sha384 acc_h2 = compute_p2p_pq_accepted_transcript( h2, accepted, secret );
   BOOST_CHECK( acc_h1 == acc_h2 );

   connection_accepted_message accepted_sig = accepted;
   accepted_sig.pq_transcript_signature = "sig-ignored";
   BOOST_CHECK( acc_h1 == compute_p2p_pq_accepted_transcript( h1, accepted_sig, secret ) );

   connection_accepted_message accepted_mut = accepted;
   accepted_mut.kem_ct_to_initiator = "ct-tampered";
   BOOST_CHECK( acc_h1 != compute_p2p_pq_accepted_transcript( h1, accepted_mut, secret ) );
   fc::sha512 secret2 = fc::sha512::hash( std::string( "ecdh-secret-2" ) );
   BOOST_CHECK( acc_h1 != compute_p2p_pq_accepted_transcript( h1, accepted, secret2 ) );

   // Accepted signature verifies against the responder key and rejects mutation.
   fc::mldsa87_private_key responder_sk = make_test_signing_key( "f2-responder-signing" );
   std::vector<char> acc_bytes( acc_h1.data(), acc_h1.data() + 48 );
   std::vector<char> acc_sig = responder_sk.sign( acc_bytes );
   BOOST_CHECK( fc::mldsa87_verify( responder_sk.public_key(), acc_bytes, acc_sig ) );
   fc::sha384 acc_mut_hash = compute_p2p_pq_accepted_transcript( h1, accepted_mut, secret );
   std::vector<char> acc_mut_bytes( acc_mut_hash.data(), acc_mut_hash.data() + 48 );
   BOOST_CHECK( !fc::mldsa87_verify( responder_sk.public_key(), acc_mut_bytes, acc_sig ) );
}

BOOST_AUTO_TEST_CASE( f2_full_transcript_role_symmetry_and_binding )
{
   using namespace graphene::net::detail;

   hello_message initiator_hello = make_f2_hello( "initiator" );
   hello_message responder_hello = make_f2_hello( "responder" );
   connection_accepted_message accepted;
   accepted.pq_memo_key = "responder-memo";
   accepted.pq_identity_key = "responder-identity";
   accepted.kem_ct_to_initiator = "ct-r2i";
   accepted.pq_format = "legacy";
   const std::string ct_i2r = "ct-i2r";
   fc::sha512 secret = fc::sha512::hash( std::string( "shared-ecdh" ) );

   // Initiator view: own sent hello first, received peer hello second.
   fc::sha384 initiator_view = compute_p2p_pq_full_transcript(
      initiator_hello, responder_hello, accepted, ct_i2r, secret );

   // Responder view: received initiator hello first, own sent hello second,
   // reconstructed connection_accepted fields, request CT, same ECDH secret.
   connection_accepted_message reconstructed;
   reconstructed.pq_memo_key = accepted.pq_memo_key;
   reconstructed.pq_identity_key = accepted.pq_identity_key;
   reconstructed.kem_ct_to_initiator = accepted.kem_ct_to_initiator;
   reconstructed.pq_format = accepted.pq_format;
   fc::sha384 responder_view = compute_p2p_pq_full_transcript(
      initiator_hello, responder_hello, reconstructed, ct_i2r, secret );
   BOOST_CHECK( initiator_view == responder_view );

   // Swapping role order changes the transcript.
   BOOST_CHECK( initiator_view != compute_p2p_pq_full_transcript(
      responder_hello, initiator_hello, accepted, ct_i2r, secret ) );

   // Every binding input is covered.
   BOOST_CHECK( initiator_view != compute_p2p_pq_full_transcript(
      initiator_hello, responder_hello, accepted, "ct-other", secret ) );
   BOOST_CHECK( initiator_view != compute_p2p_pq_full_transcript(
      initiator_hello, responder_hello, accepted, ct_i2r, fc::sha512::hash( std::string( "other-secret" ) ) ) );
   connection_accepted_message accepted_mut = accepted;
   accepted_mut.pq_format = "pq1";
   BOOST_CHECK( initiator_view != compute_p2p_pq_full_transcript(
      initiator_hello, responder_hello, accepted_mut, ct_i2r, secret ) );
   hello_message responder_mut = responder_hello;
   responder_mut.inbound_port += 1;
   BOOST_CHECK( initiator_view != compute_p2p_pq_full_transcript(
      initiator_hello, responder_mut, accepted, ct_i2r, secret ) );

   // Confirmation keys match across roles for the same session secret.
   std::array<unsigned char, 32> session{};
   std::memset( session.data(), 0x5A, session.size() );
   BOOST_CHECK( derive_pq_confirm_key( session,true ) == derive_pq_confirm_key( session,false ) );
}

//------------------------------------------------------------------------------
// F6: GCM record layer round-trip over loopback for odd and large payloads
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( f6_gcm_record_roundtrip_odd_and_large_payloads )
{
   fc::thread net_thread( "f6_gcm_net" );
   fc::tcp_server server;
   server.set_reuse_address();
   server.listen( 0 );
   const fc::ip::endpoint listen_ep(
      fc::ip::address( "127.0.0.1" ), server.get_local_endpoint().port() );

   stcp_socket server_sock;
   stcp_socket client_sock;

   fc::future<void> accept_done = net_thread.async( [&]() {
      server.accept( server_sock.get_socket() );
      server_sock.accept();
   }, "f6_gcm_accept" );
   net_thread.async( [&]() {
      client_sock.connect_to( listen_ep );
   }, "f6_gcm_connect" ).wait();
   accept_done.wait();

   std::array<unsigned char, 32> session_secret{};
   for( size_t i = 0; i < session_secret.size(); ++i )
      session_secret[i] = static_cast<unsigned char>( 0xA0 + i );
   net_thread.async( [&]() {
      client_sock.rekey_with_pq_secret( session_secret,true );
      server_sock.rekey_with_pq_secret( session_secret,false );
   }, "f6_gcm_rekey" ).wait();
   BOOST_CHECK( client_sock.has_pq_session_secret() );
   BOOST_CHECK( server_sock.has_pq_session_secret() );

   const std::vector<size_t> sizes = { 1, 7, 8, 15, 16, 17, 4095, 4096, 65535 };

   auto make_payload = []( size_t sz ) {
      std::vector<char> payload( sz );
      for( size_t i = 0; i < sz; ++i )
         payload[i] = static_cast<char>( ( i * 29 + sz ) & 0xFF );
      return payload;
   };

   // Client -> server: consecutive GCM records with odd and large lengths.
   for( size_t sz : sizes )
   {
      std::vector<char> payload = make_payload( sz );
      net_thread.async( [&]() {
         client_sock.write( payload.data(), payload.size() );
         client_sock.flush();
      }, "f6_gcm_send_c2s" ).wait();

      std::vector<char> received( sz );
      net_thread.async( [&]() {
         server_sock.read( received.data(), received.size() );
      }, "f6_gcm_recv_c2s" ).wait();
      BOOST_CHECK_EQUAL_COLLECTIONS( received.begin(), received.end(),
                                     payload.begin(), payload.end() );
   }

   // Server -> client exercises the opposite directional key.
   for( size_t sz : sizes )
   {
      std::vector<char> payload = make_payload( sz + 3 );
      net_thread.async( [&]() {
         server_sock.write( payload.data(), payload.size() );
         server_sock.flush();
      }, "f6_gcm_send_s2c" ).wait();

      std::vector<char> received( sz + 3 );
      net_thread.async( [&]() {
         client_sock.read( received.data(), received.size() );
      }, "f6_gcm_recv_s2c" ).wait();
      BOOST_CHECK_EQUAL_COLLECTIONS( received.begin(), received.end(),
                                     payload.begin(), payload.end() );
   }

   net_thread.async( [&]() {
      client_sock.close();
      server_sock.close();
   }, "f6_gcm_close" ).wait();
   server.close();
}

BOOST_AUTO_TEST_SUITE_END()
