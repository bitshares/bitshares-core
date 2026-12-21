#include <graphene/protocol/pq_memo.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/aes_gcm.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/crypto/elliptic.hpp>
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
// sender_ek || recipient_ek || sender_classical_pub || kem_ct).
// Matches the Python and JS SDKs. In hybrid mode, sender_classical_pub is the
// sender's ephemeral secp256k1 public key; in pure-PQ mode, it's 33 zero bytes.
std::vector<char> memo_context( const std::vector<char>& sender_ek,
                                const std::vector<char>& recipient_ek,
                                const std::vector<char>& sender_classical_pub,
                                const std::vector<char>& kem_ct,
                                bool hybrid )
{
   static const char base[] = "BTS-PQ-memo-v1";
   static const char hyb[]  = "BTS-PQ-memo-v1-hybrid";
   static const char pq[]   = "BTS-PQ-memo-v1-pq";
   const char* ctx = hybrid ? hyb : pq;
   const size_t ctx_len = hybrid ? sizeof(hyb) - 1 : sizeof(pq) - 1;

   constexpr size_t CLASSICAL_PUB_LEN = 33; // secp256k1 compressed public key
   std::vector<char> buf;
   buf.reserve( ctx_len + sender_ek.size() + recipient_ek.size() + sender_classical_pub.size() + kem_ct.size() );
   buf.insert( buf.end(), ctx, ctx + ctx_len );
   buf.insert( buf.end(), sender_ek.begin(), sender_ek.end() );
   buf.insert( buf.end(), recipient_ek.begin(), recipient_ek.end() );
   buf.insert( buf.end(), sender_classical_pub.begin(), sender_classical_pub.end() );
   buf.insert( buf.end(), kem_ct.begin(), kem_ct.end() );

   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   return std::vector<char>( h.data(), h.data() + 48 );
}

std::array<unsigned char, 32> derive_memo_key( const std::vector<char>& classical_ss,
                                               const std::array<unsigned char, 32>& pq_ss,
                                               const std::vector<char>& context )
{
   std::vector<char> ikm;
   ikm.reserve( classical_ss.size() + pq_ss.size() );
   ikm.insert( ikm.end(), classical_ss.begin(), classical_ss.end() );
   ikm.insert( ikm.end(), pq_ss.begin(), pq_ss.end() );
   // HKDF-SHA-384 with empty salt and the domain-separated context as info.
   auto key = fc::hybrid_sp800_56c_combine( classical_ss, 
                                            std::vector<char>( pq_ss.begin(), pq_ss.end() ),
                                            context,
                                            {}, {}, 32 );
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
   // Hybrid format: version || sender_ek || kem_ct || sender_classical_pub || nonce || aead_ct || sender_key_id || recipient_key_id
   // Pure PQ format: version || sender_ek || kem_ct || nonce || aead_ct || sender_key_id || recipient_key_id
   constexpr size_t CLASSICAL_PUB_LEN = 33;
   constexpr size_t KEY_ID_LEN = 32;
   size_t reserve_size = 1 + sender_ek.size() + kem_ct.size() + CLASSICAL_PUB_LEN + NONCE_LEN + aead_ct.size() + 2 * KEY_ID_LEN;
   std::vector<char> out;
   out.reserve( reserve_size );
   out.push_back( static_cast<char>( version_byte ) );
   out.insert( out.end(), sender_ek.begin(), sender_ek.end() );
   out.insert( out.end(), kem_ct.begin(), kem_ct.end() );
   out.insert( out.end(), sender_classical_pub.begin(), sender_classical_pub.end() );
   out.insert( out.end(), nonce.begin(), nonce.end() );
   out.insert( out.end(), aead_ct.begin(), aead_ct.end() );
   out.insert( out.end(), sender_key_id.data(), sender_key_id.data() + KEY_ID_LEN );
   out.insert( out.end(), recipient_key_id.data(), recipient_key_id.data() + KEY_ID_LEN );
   return out;
}

pq_memo_envelope pq_memo_envelope::parse( const std::vector<char>& payload )
{
   constexpr size_t CLASSICAL_PUB_LEN = 33;
   constexpr size_t KEY_ID_LEN = 32;
   const size_t minimum = 1 + SENDER_EK_LEN + KEM_CT_LEN + CLASSICAL_PUB_LEN + NONCE_LEN + TAG_LEN + 2 * KEY_ID_LEN;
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
   env.sender_classical_pub.assign( payload.begin() + pos, payload.begin() + pos + CLASSICAL_PUB_LEN );
   pos += CLASSICAL_PUB_LEN;
   std::memcpy( env.nonce.data(), payload.data() + pos, NONCE_LEN );
   pos += NONCE_LEN;
   env.aead_ct.assign( payload.begin() + pos, payload.end() - 2 * KEY_ID_LEN );
   pos = payload.size() - 2 * KEY_ID_LEN;
   std::memcpy( env.sender_key_id.data(), payload.data() + pos, KEY_ID_LEN );
   pos += KEY_ID_LEN;
   std::memcpy( env.recipient_key_id.data(), payload.data() + pos, KEY_ID_LEN );
   return env;
}

//------------------------------------------------------------------------------
// pq_memo_encrypt
//------------------------------------------------------------------------------
pq_memo_envelope pq_memo_encrypt(
   const fc::mlkem_encapsulation_key& recipient_ek,
   const std::vector<char>& plaintext,
   bool hybrid,
   const fc::optional<fc::ecc::public_key>& recipient_classical_pub )
{
   // 1. For hybrid mode: generate ephemeral secp256k1 keypair and compute classical ECDH.
   std::vector<char> sender_classical_pub(33, 0); // 33 zero bytes for pure-PQ mode
   std::vector<char> classical_ss; // empty for pure-PQ mode
   fc::ecc::private_key classical_priv; // for later use in envelope
   
   if( hybrid )
   {
      FC_ASSERT( recipient_classical_pub.valid(),
                 "pq_memo_encrypt: hybrid mode requires recipient classical public key" );
      // Generate ephemeral secp256k1 keypair
      classical_priv = fc::ecc::private_key::generate();
      // Get the public key as 33-byte compressed format
      auto sender_classical_pub_data = classical_priv.get_public_key().serialize();
      sender_classical_pub.assign( sender_classical_pub_data.begin(), sender_classical_pub_data.end() );
      FC_ASSERT( sender_classical_pub.size() == 33 );
      
      // Compute classical ECDH shared secret
      auto classical_shared = classical_priv.get_shared_secret( *recipient_classical_pub );
      classical_ss.assign( classical_shared.data(), classical_shared.data() + 32 );
   }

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
   //    For hybrid mode, combine classical and PQ shared secrets via SP 800-56C.
   auto context = memo_context( sender_ek, recipient_ek.data(),
                                hybrid ? sender_classical_pub : std::vector<char>(33, 0),
                                encaps.ciphertext, hybrid );
   auto aes_key = derive_memo_key( hybrid ? std::vector<char>(classical_ss) : std::vector<char>(),
                                   encaps.shared_secret, context );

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
   env.sender_classical_pub = hybrid ? std::move( sender_classical_pub ) : std::vector<char>(33, 0);
   std::memcpy( env.nonce.data(), box.nonce.data(), NONCE_LEN );
   env.aead_ct = std::move( box.ciphertext );
   env.aead_ct.insert( env.aead_ct.end(), box.tag.begin(), box.tag.end() );

   // MEM-01: Compute key_ids per A3 4.2: SHA-384(tag || data)[:32], tag 0 = ML-KEM-1024 EK
   {
      std::vector<char> buf;
      buf.reserve( 1 + recipient_ek.data().size() );
      buf.push_back( 0 ); // tag 0: ML-KEM-1024 EK
      buf.insert( buf.end(), recipient_ek.data().begin(), recipient_ek.data().end() );
      fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
      std::memcpy( env.recipient_key_id.data(), h.data(), 32 );
   }
   {
      std::vector<char> buf;
      buf.reserve( 1 + sender_ek.size() );
      buf.push_back( 0 ); // tag 0: ML-KEM-1024 EK
      buf.insert( buf.end(), sender_ek.begin(), sender_ek.end() );
      fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
      std::memcpy( env.sender_key_id.data(), h.data(), 32 );
   }

   return env;
}

//------------------------------------------------------------------------------
// pq_memo_decrypt
//------------------------------------------------------------------------------
std::vector<char> pq_memo_decrypt(
   const fc::mlkem_decapsulation_key& dk,
   const fc::mlkem_encapsulation_key& recipient_ek,
   const pq_memo_envelope& envelope,
   bool hybrid,
   const fc::optional<fc::ecc::private_key>& recipient_classical_priv )
{
   if( envelope.version_byte != pq_memo_envelope::version )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: unsupported envelope version" );
   if( envelope.kem_ct.size() != KEM_CT_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: invalid KEM ciphertext size" );
   if( envelope.sender_ek.size() != SENDER_EK_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: invalid sender key size" );
   if( envelope.aead_ct.size() < TAG_LEN )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: AEAD ciphertext too short" );
   if( hybrid && !recipient_classical_priv.valid() )
      FC_THROW_EXCEPTION( fc::exception, "pq_memo_decrypt: hybrid mode requires recipient classical private key" );

   // 1. Decapsulate -> PQ shared secret.
   auto shared_secret = fc::mlkem1024_decaps( dk, envelope.kem_ct );

   // 2. For hybrid mode: compute classical ECDH shared secret using sender's
   //    ephemeral classical public key (from envelope) and recipient's classical private key.
   std::vector<char> classical_ss;
   if( hybrid )
   {
      FC_ASSERT( envelope.sender_classical_pub.size() == 33,
                 "pq_memo_decrypt: hybrid envelope must contain 33-byte sender classical public key" );
      // Parse sender's ephemeral classical public key from compressed 33-byte format
      fc::ecc::public_key_data sender_classical_pub_data;
      std::memcpy( sender_classical_pub_data.data(), envelope.sender_classical_pub.data(), 33 );
      fc::ecc::public_key sender_classical_pub( sender_classical_pub_data );
      // Compute classical ECDH shared secret
      auto classical_shared = recipient_classical_priv->get_shared_secret( sender_classical_pub );
      classical_ss.assign( classical_shared.data(), classical_shared.data() + 32 );
   }

   // 2. Derive the same AES key from the bound context.
   //    For hybrid mode, combine classical and PQ shared secrets via SP 800-56C.
   auto context = memo_context( envelope.sender_ek, recipient_ek.data(),
                                envelope.sender_classical_pub, envelope.kem_ct, hybrid );
   auto aes_key = derive_memo_key( hybrid ? std::move(classical_ss) : std::vector<char>(),
                                   shared_secret, context );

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
