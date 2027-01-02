#include <graphene/protocol/key_memo.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/exception/exception.hpp>
#include <cstring>
#include <algorithm>

namespace graphene { namespace protocol {

namespace {

constexpr size_t VERSION_LEN      = 1;
constexpr size_t RECIPIENT_KEM_LEN = 1 + fc::ML_KEM_1024_ENCAP_KEY_SIZE; // tag(1) + 1568
constexpr size_t SENDER_EK_LEN    = fc::ML_KEM_1024_ENCAP_KEY_SIZE;      // 1568
constexpr size_t KEM_CT_LEN       = fc::ML_KEM_1024_CIPHERTEXT_SIZE;     // 1568
constexpr size_t NONCE_LEN        = 12;

} // namespace

//------------------------------------------------------------------------------
// key_memo_data: canonical flat serialization (FS-1A)
//------------------------------------------------------------------------------
std::vector<char> key_memo_data::serialize() const
{
   // Canonical flat payload (BSIP-139), byte-identical to the JS/Python SDKs:
   //   version(1) || recipient_kem(tag+1568) || sender_ek(1568) ||
   //   kem_ct(1568) || nonce(12) || aead_ct(var)
   size_t reserve_size = VERSION_LEN + RECIPIENT_KEM_LEN + SENDER_EK_LEN +
                         KEM_CT_LEN + NONCE_LEN + aead_ct.size();
   std::vector<char> out;
   out.reserve( reserve_size );
   out.push_back( static_cast<char>( version_byte ) );

   // recipient_kem serializes as pq_kem_key_type: tag byte + 1568 bytes,
   // exact-size, no length prefix (see pq_key.hpp custom pack/unpack).
   out.push_back( static_cast<char>( recipient_kem.which() ) );
   out.insert( out.end(), recipient_kem.data().begin(), recipient_kem.data().end() );

   out.insert( out.end(), sender_ek.begin(), sender_ek.end() );
   out.insert( out.end(), kem_ct.begin(), kem_ct.end() );
   out.insert( out.end(), nonce.begin(), nonce.end() );
   out.insert( out.end(), aead_ct.begin(), aead_ct.end() );
   return out;
}

key_memo_data key_memo_data::parse( const std::vector<char>& payload )
{
   const size_t minimum = VERSION_LEN + RECIPIENT_KEM_LEN + SENDER_EK_LEN +
                          KEM_CT_LEN + NONCE_LEN + 1; // at least 1 byte aead_ct
   if( payload.size() < minimum )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: payload too short" );

   key_memo_data km;
   size_t pos = 0;

   km.version_byte = static_cast<uint8_t>( payload[pos++] );
   if( km.version_byte != version )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: unsupported key_memo_data version" );

   // recipient_kem: tag byte + 1568 bytes (pq_kem_key_type exact-size).
   uint8_t kem_tag = static_cast<uint8_t>( payload[pos++] );
   if( kem_tag != 0 )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: only ML-KEM-1024 EK (tag 0) supported" );
   std::vector<char> kem_data( payload.begin() + pos,
                               payload.begin() + pos + fc::ML_KEM_1024_ENCAP_KEY_SIZE );
   pos += fc::ML_KEM_1024_ENCAP_KEY_SIZE;
   km.recipient_kem = pq_kem_key_type( kem_data );

   km.sender_ek.assign( payload.begin() + pos,
                        payload.begin() + pos + SENDER_EK_LEN );
   pos += SENDER_EK_LEN;
   km.kem_ct.assign( payload.begin() + pos,
                     payload.begin() + pos + KEM_CT_LEN );
   pos += KEM_CT_LEN;
   std::memcpy( km.nonce.data(), payload.data() + pos, NONCE_LEN );
   pos += NONCE_LEN;
   km.aead_ct.assign( payload.begin() + pos, payload.end() );
   return km;
}

void key_memo_data::validate() const
{
   if( version_byte != version )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: unsupported key_memo_data version" );
   if( recipient_kem.which() != 0 )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: only ML-KEM-1024 EK (tag 0) supported" );
   if( recipient_kem.data().size() != fc::ML_KEM_1024_ENCAP_KEY_SIZE )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: recipient_kem must be 1568 bytes" );
   if( sender_ek.size() != SENDER_EK_LEN )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: sender_ek must be 1568 bytes" );
   if( kem_ct.size() != KEM_CT_LEN )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: kem_ct must be 1568 bytes" );
   if( aead_ct.empty() )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: aead_ct must not be empty" );
   // Plaintext bound: AES-256-GCM plaintext = 4-byte checksum + message.
   // Max plaintext 512 B => max message 508 B. aead_ct = plaintext + 16-byte tag.
   if( aead_ct.size() > KEY_MEMO_MAX_PLAINTEXT + 16 )
      FC_THROW_EXCEPTION( fc::exception, "key_memo: aead_ct exceeds 512-byte plaintext bound" );
}

//------------------------------------------------------------------------------
// key_memo_key_hash: SHA-384([tag][data])[:20] for binding assert (FS-1A)
//------------------------------------------------------------------------------
pq_key_hash_type key_memo_key_hash( const pq_kem_key_type& kem )
{
   return pq_key_hash_raw( kem.which(), kem.data() );
}

} } // namespace graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_memo_data )
