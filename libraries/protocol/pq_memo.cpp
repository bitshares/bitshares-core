#include <graphene/protocol/pq_memo.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <cstring>
#include <sstream>

namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// pq_memo_encrypt
//------------------------------------------------------------------------------
pq_memo_envelope pq_memo_encrypt(
   const fc::mlkem_encapsulation_key& recipient_ek,
   const fc::ecc::public_key& sender_pq_key,
   const std::vector<char>& plaintext )
{
   // 1. Generate ephemeral ML-KEM-1024 keypair
   auto kp = fc::mlkem1024_keypair();

   // 2. Encapsulate to recipient's ML-KEM encapsulation key -> shared secret
   auto encaps = fc::mlkem1024_encaps( recipient_ek );
   if( encaps.ciphertext.size() != fc::ML_KEM_1024_CIPHERTEXT_SIZE )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid KEM ciphertext size" );
   if( encaps.shared_secret.size() != fc::ML_KEM_1024_SHARED_SECRET_SIZE )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid shared secret size" );

   // 3. Derive AES-256-GCM key: SHA-384(shared_secret || "BTS-PQ-MEMO/v1")[0:32]
   unsigned char kdf_input[ fc::ML_KEM_1024_SHARED_SECRET_SIZE + 16 ];
   std::memcpy( kdf_input, encaps.shared_secret.data(), fc::ML_KEM_1024_SHARED_SECRET_SIZE );
   std::memcpy( kdf_input + fc::ML_KEM_1024_SHARED_SECRET_SIZE, "BTS-PQ-MEMO/v1", 16 );

   unsigned char derived_key[ 48 ];   // SHA-384 output; AES key is the first 32 bytes
   unsigned int derived_key_len = 0;
   EVP_MD_CTX* kdf_ctx = EVP_MD_CTX_new();
   if( !kdf_ctx )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: cannot create KDF context" );
   if( EVP_DigestInit_ex( kdf_ctx, EVP_sha384(), nullptr ) != 1 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: KDF init failed" );
   if( EVP_DigestUpdate( kdf_ctx, kdf_input, sizeof(kdf_input) ) != 1 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: KDF update failed" );
   if( EVP_DigestFinal_ex( kdf_ctx, derived_key, &derived_key_len ) != 1 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: KDF final failed" );
   EVP_MD_CTX_free( kdf_ctx );
   if( derived_key_len != sizeof( derived_key ) )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: unexpected KDF output length" );

   std::array<unsigned char, 32> aes_key;
   std::memcpy( aes_key.data(), derived_key, aes_key.size() );

   // 4. Encrypt memo with AES-256-GCM
   fc::aes_gcm_sealed_box box = fc::aes_256_gcm_seal( aes_key, plaintext );
   if( box.nonce.size() != 12 || box.tag.size() != 16 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid AES-GCM output" );

   // 5. Compute key IDs
   const auto& sender_pk_data = sender_pq_key.serialize();
   std::vector<char> sender_pk_bytes( sender_pk_data.begin(), sender_pk_data.end() );
   fc::sha256 sender_id = pq_key_id( sender_pk_bytes );
   // Recipient key ID = SHA-256 of encapsulation key bytes
   fc::sha256 recipient_id = pq_key_id( recipient_ek.data() );

   pq_memo_envelope env;
   env.version_byte = pq_memo_envelope::version;
   env.recipient_key_id = recipient_id;
   env.sender_key_id = sender_id;
   env.kem_ct = std::move( encaps.ciphertext );
   std::memcpy( env.nonce.data(), box.nonce.data(), 12 );
   env.aead_ct = box.ciphertext;
   env.aead_ct.insert( env.aead_ct.end(), box.tag.begin(), box.tag.end() );

   return env;
}

//------------------------------------------------------------------------------
// pq_memo_decrypt
//------------------------------------------------------------------------------
std::vector<char> pq_memo_decrypt(
   const fc::mlkem_decapsulation_key& dk,
   const pq_memo_envelope& envelope )
{
   // Verify version
   if( envelope.version_byte != pq_memo_envelope::version )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: unsupported envelope version" );

   // Verify KEM ciphertext size
   if( envelope.kem_ct.size() != fc::ML_KEM_1024_CIPHERTEXT_SIZE )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: invalid KEM ciphertext size" );

   // 1. Decapsulate KEM ciphertext -> shared secret
   std::array<unsigned char, 32> shared_secret = fc::mlkem1024_decaps( dk, envelope.kem_ct );

   // 2. Derive same AES key: SHA-384(shared_secret || "BTS-PQ-MEMO/v1")[0:32]
   unsigned char kdf_input[ fc::ML_KEM_1024_SHARED_SECRET_SIZE + 16 ];
   std::memcpy( kdf_input, shared_secret.data(), fc::ML_KEM_1024_SHARED_SECRET_SIZE );
   std::memcpy( kdf_input + fc::ML_KEM_1024_SHARED_SECRET_SIZE, "BTS-PQ-MEMO/v1", 16 );

   unsigned char derived_key[ 48 ];   // SHA-384 output; AES key is the first 32 bytes
   unsigned int derived_key_len = 0;
   EVP_MD_CTX* kdf_ctx = EVP_MD_CTX_new();
   if( !kdf_ctx )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: cannot create KDF context" );
   if( EVP_DigestInit_ex( kdf_ctx, EVP_sha384(), nullptr ) != 1 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: KDF init failed" );
   if( EVP_DigestUpdate( kdf_ctx, kdf_input, sizeof(kdf_input) ) != 1 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: KDF update failed" );
   if( EVP_DigestFinal_ex( kdf_ctx, derived_key, &derived_key_len ) != 1 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: KDF final failed" );
   EVP_MD_CTX_free( kdf_ctx );
   if( derived_key_len != sizeof( derived_key ) )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: unexpected KDF output length" );

   std::array<unsigned char, 32> aes_key;
   std::memcpy( aes_key.data(), derived_key, aes_key.size() );

   // 3. Split AEAD ciphertext into ciphertext + tag
   if( envelope.aead_ct.size() < 16 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: AEAD ciphertext too short" );
   std::vector<char> ct( envelope.aead_ct.begin(),
                         envelope.aead_ct.end() - 16 );
   std::vector<char> tag( envelope.aead_ct.end() - 16, envelope.aead_ct.end() );

   // 4. Decrypt with AES-256-GCM (fail-closed: throws on authentication failure)
   fc::aes_gcm_sealed_box box;
   box.nonce.assign( envelope.nonce.begin(), envelope.nonce.end() );
   box.ciphertext = std::move( ct );
   box.tag = std::move( tag );

   return fc::aes_256_gcm_open( aes_key, box );
}

//------------------------------------------------------------------------------
// pq_key_id
//------------------------------------------------------------------------------
fc::sha256 pq_key_id( const std::vector<char>& public_key_bytes )
{
   return fc::sha256::hash( public_key_bytes.data(), public_key_bytes.size() );
}

} } // graphene::protocol
