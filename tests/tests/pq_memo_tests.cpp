#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq_memo.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/mlkem.hpp>

#include <vector>
#include <string>

using graphene::protocol::pq_memo_encrypt;
using graphene::protocol::pq_memo_decrypt;
using graphene::protocol::pq_memo_envelope;

BOOST_AUTO_TEST_SUITE( pq_memo_tests )

namespace {

std::vector<char> bytes( const std::string& s )
{
   return std::vector<char>( s.begin(), s.end() );
}

} // namespace

BOOST_AUTO_TEST_CASE( roundtrip_recovers_plaintext )
{
   auto kp = fc::mlkem1024_keypair();
   const auto& pk = kp.first;
   std::vector<char> plaintext = bytes( "secret memo" );

   auto env = pq_memo_encrypt( pk, plaintext, false, fc::optional<fc::ecc::public_key>() );

   BOOST_CHECK_EQUAL( env.version_byte, pq_memo_envelope::version );
   BOOST_CHECK_EQUAL( env.sender_ek.size(), fc::ML_KEM_1024_ENCAP_KEY_SIZE );
   BOOST_CHECK_EQUAL( env.kem_ct.size(), fc::ML_KEM_1024_CIPHERTEXT_SIZE );
   BOOST_CHECK_EQUAL( env.nonce.size(), 12 );
   BOOST_CHECK_GT( env.aead_ct.size(), 16 );

   auto decrypted = pq_memo_decrypt( kp.second, pk, env, false, fc::optional<fc::ecc::private_key>() );
   BOOST_CHECK_EQUAL_COLLECTIONS( decrypted.begin(), decrypted.end(),
                                  plaintext.begin(), plaintext.end() );
}

BOOST_AUTO_TEST_CASE( canonical_payload_layout )
{
   auto kp = fc::mlkem1024_keypair();
   std::vector<char> plaintext = bytes( "layout" );
   auto env = pq_memo_encrypt( kp.first, plaintext, false, fc::optional<fc::ecc::public_key>() );

   auto payload = env.serialize();

   // 1 version + 1568 sender ek + 1568 kem ct + 33 sender_classical_pub +
   // 12 nonce + ct||tag + 32 sender_key_id + 32 recipient_key_id (MEM-01)
   BOOST_CHECK_EQUAL( payload[0], static_cast<char>( 1 ) );
   BOOST_CHECK_EQUAL( payload.size(),
                      1 + fc::ML_KEM_1024_ENCAP_KEY_SIZE +
                      fc::ML_KEM_1024_CIPHERTEXT_SIZE + 33 + 12 +
                      env.aead_ct.size() + 32 + 32 );

   auto parsed = pq_memo_envelope::parse( payload );
   BOOST_CHECK( parsed == env );
}

BOOST_AUTO_TEST_CASE( wrong_key_fails_closed )
{
   auto kp1 = fc::mlkem1024_keypair();
   auto kp2 = fc::mlkem1024_keypair();
   std::vector<char> plaintext = bytes( "secret" );

   auto env = pq_memo_encrypt( kp1.first, plaintext, false, fc::optional<fc::ecc::public_key>() );

   BOOST_CHECK_THROW( pq_memo_decrypt( kp2.second, kp2.first, env, false, fc::optional<fc::ecc::private_key>() ), fc::exception );
}

BOOST_AUTO_TEST_CASE( tampered_aead_ciphertext_fails_closed )
{
   auto kp = fc::mlkem1024_keypair();
   auto env = pq_memo_encrypt( kp.first, bytes( "test" ), false, fc::optional<fc::ecc::public_key>() );

   env.aead_ct[0] ^= 0xff;

   BOOST_CHECK_THROW( pq_memo_decrypt( kp.second, kp.first, env, false, fc::optional<fc::ecc::private_key>() ), fc::exception );
}

BOOST_AUTO_TEST_CASE( tampered_kem_ciphertext_fails_closed )
{
   auto kp = fc::mlkem1024_keypair();
   auto env = pq_memo_encrypt( kp.first, bytes( "test" ), false, fc::optional<fc::ecc::public_key>() );

   env.kem_ct[0] ^= 0xff;

   BOOST_CHECK_THROW( pq_memo_decrypt( kp.second, kp.first, env, false, fc::optional<fc::ecc::private_key>() ), fc::exception );
}

BOOST_AUTO_TEST_CASE( mismatched_recipient_ek_fails_closed )
{
   // The recipient EK is bound into the KDF context. Decrypting with a
   // decapsulation key that does not match the supplied EK must fail.
   auto kp = fc::mlkem1024_keypair();
   auto other = fc::mlkem1024_keypair();
   auto env = pq_memo_encrypt( kp.first, bytes( "binding" ), false, fc::optional<fc::ecc::public_key>() );

   BOOST_CHECK_THROW( pq_memo_decrypt( kp.second, other.first, env, false, fc::optional<fc::ecc::private_key>() ), fc::exception );
}

BOOST_AUTO_TEST_CASE( hybrid_context_is_distinct )
{
   auto kp = fc::mlkem1024_keypair();
   // For hybrid mode, we need a classical key pair for the recipient
   auto classical_kp = fc::ecc::private_key::generate();
   auto classical_pub = classical_kp.get_public_key();

   auto env = pq_memo_encrypt( kp.first, bytes( "hybrid" ), true, classical_pub );

   BOOST_CHECK_THROW( pq_memo_decrypt( kp.second, kp.first, env, false, fc::optional<fc::ecc::private_key>() ),
                      fc::exception );

   auto plain = pq_memo_decrypt( kp.second, kp.first, env, true, classical_kp );
   auto expected = bytes( "hybrid" );
   BOOST_CHECK_EQUAL_COLLECTIONS( plain.begin(), plain.end(),
                                  expected.begin(), expected.end() );
}

BOOST_AUTO_TEST_CASE( ephemeral_keys_are_unique_per_memo )
{
   auto kp = fc::mlkem1024_keypair();
   std::vector<char> msg1 = bytes( "hello" );
   std::vector<char> msg2 = bytes( "goodbye" );

   auto env1 = pq_memo_encrypt( kp.first, msg1, false, fc::optional<fc::ecc::public_key>() );
   auto env2 = pq_memo_encrypt( kp.first, msg2, false, fc::optional<fc::ecc::public_key>() );

   BOOST_CHECK( env1.sender_ek != env2.sender_ek );
   BOOST_CHECK( env1.kem_ct != env2.kem_ct );
   BOOST_CHECK( env1.aead_ct != env2.aead_ct );

   auto dec1 = pq_memo_decrypt( kp.second, kp.first, env1, false, fc::optional<fc::ecc::private_key>() );
   auto dec2 = pq_memo_decrypt( kp.second, kp.first, env2, false, fc::optional<fc::ecc::private_key>() );
   BOOST_CHECK_EQUAL_COLLECTIONS( dec1.begin(), dec1.end(), msg1.begin(), msg1.end() );
   BOOST_CHECK_EQUAL_COLLECTIONS( dec2.begin(), dec2.end(), msg2.begin(), msg2.end() );
}

BOOST_AUTO_TEST_CASE( unsupported_version_is_rejected )
{
   auto kp = fc::mlkem1024_keypair();
   auto env = pq_memo_encrypt( kp.first, bytes( "x" ), false, fc::optional<fc::ecc::public_key>() );
   auto payload = env.serialize();
   payload[0] = 0x02;

   BOOST_CHECK_THROW( pq_memo_envelope::parse( payload ), fc::exception );
}

BOOST_AUTO_TEST_SUITE_END()
