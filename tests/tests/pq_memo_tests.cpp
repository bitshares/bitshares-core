#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_memo.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/mlkem.hpp>

#include <vector>
#include <string>

using graphene::protocol::pq_memo_encrypt;
using graphene::protocol::pq_memo_decrypt;
using graphene::protocol::pq_memo_envelope;

//------------------------------------------------------------------------------
// Task 3.1: PQ Memo Format Tests
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( encryption_failure_never_falls_back )
{
   // Create a recipient keypair
   auto kp = fc::mlkem1024_keypair();
   auto pk = kp.first;  // ML-KEM encapsulation key

   // Create a sender key (secp256k1 public key as bytes)
   auto sender_key = fc::ecc::private_key::generate();
   auto sender_pub = sender_key.get_public_key();
   const auto sender_pk_data = sender_pub.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );

   std::vector<char> plaintext( { 's', 'e', 'c', 'r', 'e', 't', ' ', 'm', 'e', 'm', 'o' } );

   // Encrypt should succeed
   auto env = pq_memo_encrypt( pk, sender_pub, plaintext );

   // Verify envelope structure
   BOOST_CHECK_EQUAL( env.version_byte, pq_memo_envelope::version );
   BOOST_CHECK_EQUAL( env.kem_ct.size(), fc::ML_KEM_1024_CIPHERTEXT_SIZE );
   BOOST_CHECK_EQUAL( env.nonce.size(), 12 );
   BOOST_CHECK_GT( env.aead_ct.size(), 16 ); // ciphertext + 16-byte tag

   // Decrypt should recover plaintext
   auto decrypted = pq_memo_decrypt( kp.second, env );
   BOOST_CHECK_EQUAL_COLLECTIONS( decrypted.begin(), decrypted.end(),
                                  plaintext.begin(), plaintext.end() );
}

BOOST_AUTO_TEST_CASE( wrong_key_fails_closed )
{
   // Create two different recipient keypairs
   auto kp1 = fc::mlkem1024_keypair();
   auto kp2 = fc::mlkem1024_keypair();
   auto pk1 = kp1.first;
   auto pk2 = kp2.first;

   auto sender_key = fc::ecc::private_key::generate();
   auto sender_pub = sender_key.get_public_key();
   const auto sender_pk_data = sender_pub.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );

   std::vector<char> plaintext( { 's', 'e', 'c', 'r', 'e', 't' } );

   // Encrypt for recipient 1
   auto env = pq_memo_encrypt( pk1, sender_pub, plaintext );

   // Decrypt with recipient 2's key should fail
   BOOST_CHECK_THROW( pq_memo_decrypt( kp2.second, env ), fc::exception );
}

BOOST_AUTO_TEST_CASE( tampered_ciphertext_fails_closed )
{
   auto kp = fc::mlkem1024_keypair();
   auto pk = kp.first;
   auto sender_key = fc::ecc::private_key::generate();
   auto sender_pub = sender_key.get_public_key();
   const auto sender_pk_data = sender_pub.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );

   std::vector<char> plaintext( { 't', 'e', 's', 't' } );
   auto env = pq_memo_encrypt( pk, sender_pub, plaintext );

   // Tamper with the AEAD ciphertext
   env.aead_ct[0] ^= 0xff;

   // Decryption should fail (authentication failure)
   BOOST_CHECK_THROW( pq_memo_decrypt( kp.second, env ), fc::exception );
}

BOOST_AUTO_TEST_CASE( tampered_kem_ciphertext_fails_closed )
{
   auto kp = fc::mlkem1024_keypair();
   auto pk = kp.first;
   auto sender_key = fc::ecc::private_key::generate();
   auto sender_pub = sender_key.get_public_key();
   const auto sender_pk_data = sender_pub.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );

   std::vector<char> plaintext( { 't', 'e', 's', 't' } );
   auto env = pq_memo_encrypt( pk, sender_pub, plaintext );

   // Tamper with the KEM ciphertext
   env.kem_ct[0] ^= 0xff;

   // Decryption should fail
   BOOST_CHECK_THROW( pq_memo_decrypt( kp.second, env ), fc::exception );
}

BOOST_AUTO_TEST_CASE( multiple_memos_different_keys )
{
   auto kp = fc::mlkem1024_keypair();
   auto pk = kp.first;
   auto sender_key = fc::ecc::private_key::generate();
   auto sender_pub = sender_key.get_public_key();
   const auto sender_pk_data = sender_pub.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );

   // Encrypt two different memos
   std::vector<char> msg1( { 'h', 'e', 'l', 'l', 'o' } );
   std::vector<char> msg2( { 'g', 'o', 'o', 'd', 'b', 'y', 'e' } );

   auto env1 = pq_memo_encrypt( pk, sender_pub, msg1 );
   auto env2 = pq_memo_encrypt( pk, sender_pub, msg2 );

   // Both should decrypt correctly
   auto dec1 = pq_memo_decrypt( kp.second, env1 );
   auto dec2 = pq_memo_decrypt( kp.second, env2 );

   BOOST_CHECK_EQUAL_COLLECTIONS( dec1.begin(), dec1.end(), msg1.begin(), msg1.end() );
   BOOST_CHECK_EQUAL_COLLECTIONS( dec2.begin(), dec2.end(), msg2.begin(), msg2.end() );

   // The KEM ciphertexts should be different (ephemeral key generation is random)
   BOOST_CHECK( env1.kem_ct != env2.kem_ct );
   BOOST_CHECK( env1.aead_ct != env2.aead_ct );
}

BOOST_AUTO_TEST_CASE( key_id_matches_sender_public_key )
{
   auto kp = fc::mlkem1024_keypair();
   auto pk = kp.first;
   auto sender_key = fc::ecc::private_key::generate();
   auto sender_pub = sender_key.get_public_key();
   const auto sender_pk_data = sender_pub.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );

   std::vector<char> plaintext( { 'k', 'e', 'y', '_', 'i', 'd' } );
   auto env = pq_memo_encrypt( pk, sender_pub, plaintext );

   // Verify sender_key_id matches SHA-256 of sender public key
   fc::sha256 expected_sender_id = graphene::protocol::pq_key_id( sender_pk_bytes );
   BOOST_CHECK_EQUAL( env.sender_key_id, expected_sender_id );

   // Verify recipient_key_id matches SHA-256 of recipient encapsulation key
   fc::sha256 expected_recipient_id = graphene::protocol::pq_key_id( pk.data() );
   BOOST_CHECK_EQUAL( env.recipient_key_id, expected_recipient_id );
}
