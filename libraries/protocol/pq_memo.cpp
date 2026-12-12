#include <graphene/protocol/pq_memo.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/aes_gcm.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/exception/exception.hpp>
#include <cstring>
#include <algorithm>

namespace graphene { namespace protocol {

namespace {

constexpr size_t SENDER_EK_LEN = fc::ML_KEM_1024_ENCAP_KEY_SIZE;      // 1568
constexpr size_t KEM_CT_LEN    = fc::ML_KEM_1024_CIPHERTEXT_SIZE;     // 1568
constexpr size_t NONCE_LEN     = 12;
constexpr size_t TAG_LEN       = 16;
constexpr size_t CHECKSUM_LEN  = 4;

// Domain-separated context: SHA-384("BTS-PQ-memo-v1"[||"-hybrid"] ||
// sender_ek || recipient_ek || kem_ct). Matches the Python and JS SDKs.
std::vector<char> memo_context( const std::vector<char>& sender_ek,
                                const std::vector<char>& recipient_ek,
                                const std::vector<char>& kem_ct,
                                bool hybrid )
{
   static const char base[] = "BTS-PQ-memo-v1";
   static const char hyb[]  = "BTS-PQ-memo-v1-hybrid";
   static const char pq[]   = "BTS-PQ-memo-v1-pq";
   const char* ctx = hybrid ? hyb : pq;
   const size_t ctx_len = hybrid ? sizeof(hyb) - 1 : sizeof(pq) - 1;

   std::vector<char> buf;
   buf.reserve( ctx_len + sender_ek.size() + recipient_ek.size() + kem_ct.size() );
   buf.insert( buf.end(), ctx, ctx + ctx_len );
   buf.insert( buf.end(), sender_ek.begin(), sender_ek.end() );
   buf.insert( buf.end(), recipient_ek.begin(), recipient_ek.end() );
   buf.insert( buf.end(), kem_ct.begin(), kem_ct.end() );

   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   return std::vector<char>( h.data(), h.data() + 48 );
}

std::array<unsigned char, 32> derive_memo_key( const std::array<unsigned char, 32>& ss,
                                               const std::vector<char>& context )
{
   std::vector<char> ikm( ss.begin(), ss.end() );
   // HKDF-SHA-384 with empty salt and the domain-separated context as info.
   auto key = fc::hybrid_sp800_56c_combine( /*classical=*/{}, ikm, context, {}, {}, 32 );
   if( key.size() != 32 )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo: unexpected derived key length" );
   std::array<unsigned char, 32> out;
   std::memcpy( out.data(), key.data(), 32 );
   return out;
}

} // namespace

//------------------------------------------------------------------------------
// pq_memo_envelope: canonical flat serialization
//------------------------------------------------------------------------------
std::vector<char> pq_memo_envelope::serialize() const
{
   std::vector<char> out;
   out.reserve( 1 + sender_ek.size() + kem_ct.size() + NONCE_LEN + aead_ct.size() );
   out.push_back( static_cast<char>( version_byte ) );
   out.insert( out.end(), sender_ek.begin(), sender_ek.end() );
   out.insert( out.end(), kem_ct.begin(), kem_ct.end() );
   out.insert( out.end(), nonce.begin(), nonce.end() );
   out.insert( out.end(), aead_ct.begin(), aead_ct.end() );
   return out;
}

pq_memo_envelope pq_memo_envelope::parse( const std::vector<char>& payload )
{
   const size_t minimum = 1 + SENDER_EK_LEN + KEM_CT_LEN + NONCE_LEN + TAG_LEN;
   if( payload.size() < minimum )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo: payload too short" );

   pq_memo_envelope env;
   size_t pos = 0;
   env.version_byte = static_cast<uint8_t>( payload[pos++] );
   if( env.version_byte != version )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo: unsupported envelope version" );

   env.sender_ek.assign( payload.begin() + pos, payload.begin() + pos + SENDER_EK_LEN );
   pos += SENDER_EK_LEN;
   env.kem_ct.assign( payload.begin() + pos, payload.begin() + pos + KEM_CT_LEN );
   pos += KEM_CT_LEN;
   std::memcpy( env.nonce.data(), payload.data() + pos, NONCE_LEN );
   pos += NONCE_LEN;
   env.aead_ct.assign( payload.begin() + pos, payload.end() );
   return env;
}

//------------------------------------------------------------------------------
// pq_memo_encrypt
//------------------------------------------------------------------------------
pq_memo_envelope pq_memo_encrypt(
   const fc::mlkem_encapsulation_key& recipient_ek,
   const std::vector<char>& plaintext,
   bool hybrid )
{
   // 1. Generate the sender ephemeral ML-KEM-1024 key pair.
   auto kp = fc::mlkem1024_keypair();
   const auto& sender_ek = kp.first.data();
   if( sender_ek.size() != SENDER_EK_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid sender encapsulation key size" );

   // 2. Encapsulate to the recipient -> shared secret + ciphertext.
   auto encaps = fc::mlkem1024_encaps( recipient_ek );
   if( encaps.ciphertext.size() != KEM_CT_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid KEM ciphertext size" );
   if( encaps.shared_secret.size() != fc::ML_KEM_1024_SHARED_SECRET_SIZE )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid shared secret size" );

   // 3. Derive the AES-256-GCM key with HKDF-SHA-384 and a bound context.
   auto context = memo_context( sender_ek, recipient_ek.data(), encaps.ciphertext, hybrid );
   auto aes_key = derive_memo_key( encaps.shared_secret, context );

   // 4. Plaintext = SHA-256(message)[0:4] || message.
   //
   // DEVIATION NOTE (AD-29): SHA-256 is used here for the memo checksum, not SHA-384.
   // SHA-384 is used for PQ key derivation (derive_memo_key) and base58 checksums
   // (pq_key.cpp), per Spec §7.1/CNSA 2.0. SHA-256 for the checksum is deliberate:
   // the checksum is authenticated by AES-256-GCM anyway (it lies inside the
   // AEAD plaintext), so a weaker hash does not weaken confidentiality or
   // integrity. SHA-256 keeps the checksum small (4 bytes) and matches what the
   // Python/JS SDKs compute for the memo integrity tag.
   fc::sha256 checksum = fc::sha256::hash( plaintext.data(), plaintext.size() );
   std::vector<char> gcm_plain( checksum.data(), checksum.data() + CHECKSUM_LEN );
   gcm_plain.insert( gcm_plain.end(), plaintext.begin(), plaintext.end() );

   // 5. Encrypt with AES-256-GCM.
   fc::aes_gcm_sealed_box box = fc::aes_256_gcm_seal( aes_key, gcm_plain );
   if( box.nonce.size() != NONCE_LEN || box.tag.size() != TAG_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_encrypt: invalid AES-GCM output" );

   pq_memo_envelope env;
   env.version_byte = pq_memo_envelope::version;
   env.sender_ek = sender_ek;
   env.kem_ct = std::move( encaps.ciphertext );
   std::memcpy( env.nonce.data(), box.nonce.data(), NONCE_LEN );
   env.aead_ct = std::move( box.ciphertext );
   env.aead_ct.insert( env.aead_ct.end(), box.tag.begin(), box.tag.end() );
   return env;
}

//------------------------------------------------------------------------------
// pq_memo_decrypt
//------------------------------------------------------------------------------
std::vector<char> pq_memo_decrypt(
   const fc::mlkem_decapsulation_key& dk,
   const fc::mlkem_encapsulation_key& recipient_ek,
   const pq_memo_envelope& envelope,
   bool hybrid )
{
   if( envelope.version_byte != pq_memo_envelope::version )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: unsupported envelope version" );
   if( envelope.kem_ct.size() != KEM_CT_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: invalid KEM ciphertext size" );
   if( envelope.sender_ek.size() != SENDER_EK_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: invalid sender key size" );
   if( envelope.aead_ct.size() < TAG_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: AEAD ciphertext too short" );

   // 1. Decapsulate -> shared secret.
   auto shared_secret = fc::mlkem1024_decaps( dk, envelope.kem_ct );

   // 2. Derive the same AES key from the bound context.
   auto context = memo_context( envelope.sender_ek, recipient_ek.data(),
                                envelope.kem_ct, hybrid );
   auto aes_key = derive_memo_key( shared_secret, context );

   // 3. Split ciphertext and tag, then decrypt (throws on authentication failure).
   fc::aes_gcm_sealed_box box;
   box.nonce.assign( envelope.nonce.begin(), envelope.nonce.end() );
   box.ciphertext.assign( envelope.aead_ct.begin(), envelope.aead_ct.end() - TAG_LEN );
   box.tag.assign( envelope.aead_ct.end() - TAG_LEN, envelope.aead_ct.end() );

   std::vector<char> gcm_plain = fc::aes_256_gcm_open( aes_key, box );
   if( gcm_plain.size() < CHECKSUM_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: plaintext too short" );

   // 4. Verify the authenticated checksum.
   //
   // DEVIATION NOTE (AD-29): SHA-256 is used here for the memo checksum, matching
   // pq_memo_encrypt. See the deviation note there for the rationale: SHA-384 is
   // used for key derivation and base58 checksums per Spec §7.1/CNSA 2.0, but
   // SHA-256 suffices for the AEAD-authenticated checksum.
   std::vector<char> message( gcm_plain.begin() + CHECKSUM_LEN, gcm_plain.end() );
   fc::sha256 expected = fc::sha256::hash( message.data(), message.size() );
   if( !std::equal( gcm_plain.begin(), gcm_plain.begin() + CHECKSUM_LEN, expected.data() ) )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: checksum verification failure" );

   return message;
}

//------------------------------------------------------------------------------
// pq_key_id
//------------------------------------------------------------------------------
fc::sha256 pq_key_id( const pq_public_key_type& key )
{
   return key.key_id();
}

} } // namespace graphene::protocol
