#pragma once
#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/aes_gcm.hpp>
#include <fc/exception/exception.hpp>
#include <array>
#include <vector>
#include <string>

namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// BTS-PQ-1 Task 3.1: PQ Memo Format (BSIP-139, spec §5.2 and Appendix F.4)
//
// Canonical flat payload, byte-identical to the Python and JS SDKs:
//   version (1 B, 0x01) ||
//   sender ephemeral ML-KEM-1024 encapsulation key (1568 B) ||
//   ML-KEM-1024 ciphertext encapsulated to the recipient (1568 B) ||
//   AES-256-GCM nonce (12 B) ||
//   AES-256-GCM ciphertext || 16-byte tag
//
// Key derivation:
//   context = SHA-384("BTS-PQ-memo-v1" [ || "-hybrid" ] ||
//                     sender_ek || recipient_ek || kem_ct)
//   key     = HKDF-SHA-384(ikm = shared_secret, salt = "", info = context, L = 32)
//
// The GCM plaintext is SHA-256(message)[0:4] || message. The checksum is
// authenticated by GCM, not appended as a malleable MAC.
//------------------------------------------------------------------------------
struct pq_memo_envelope
{
   static constexpr uint8_t version = 1;

   uint8_t  version_byte = version;      // always 1
   std::vector<char> sender_ek;          // ephemeral ML-KEM-1024 EK (1568 B)
   std::vector<char> kem_ct;             // ML-KEM-1024 ciphertext (1568 B)
   std::vector<char> sender_classical_pub; // ephemeral secp256k1 classical PK (33 B), hybrid only
   std::array<unsigned char, 12> nonce;  // AES-256-GCM nonce
   std::vector<char> aead_ct;            // ciphertext + 16-byte tag
   fc::sha256 sender_key_id;             // SHA-384(tag||data)[:32] of sender's PQ key (A3 4.2)
   fc::sha256 recipient_key_id;          // SHA-384(tag||data)[:32] of recipient's PQ key (A3 4.2)

   pq_memo_envelope() = default;

   /// Serialize to the canonical flat payload shared with the JS/Python SDKs.
   /// Hybrid format: version || sender_ek || kem_ct || sender_classical_pub || nonce || aead_ct
   /// Pure PQ format:  version || sender_ek || kem_ct || nonce || aead_ct (sender_classical_pub is 33 zero bytes)
   std::vector<char> serialize() const;

   /// Parse a canonical flat payload. Throws on any size or version error.
   static pq_memo_envelope parse( const std::vector<char>& payload );

   bool operator==( const pq_memo_envelope& o ) const
   {
      return version_byte == o.version_byte &&
             sender_ek == o.sender_ek &&
             kem_ct == o.kem_ct &&
             sender_classical_pub == o.sender_classical_pub &&
             nonce == o.nonce &&
             aead_ct == o.aead_ct &&
             sender_key_id == o.sender_key_id &&
             recipient_key_id == o.recipient_key_id;
   }
   bool operator!=( const pq_memo_envelope& o ) const { return !(*this == o); }
};

// Encrypt a memo for a recipient with an ML-KEM encapsulation key.
// The sender ephemeral key pair is generated inside this function.
// For hybrid mode (during transition window), also provide the recipient's
// classical secp256k1 memo public key; an ephemeral secp256k1 keypair is
// generated and the classical ECDH shared secret is combined with the PQ
// shared secret via HKDF-SHA-384 (SP 800-56C).
// Fail-closed: throws fc::exception on any encryption failure.
pq_memo_envelope pq_memo_encrypt(
   const fc::mlkem_encapsulation_key& recipient_ek,
   const std::vector<char>& plaintext,
   bool hybrid = false,
   const fc::optional<fc::ecc::public_key>& recipient_classical_pub = fc::optional<fc::ecc::public_key>() );

// Decrypt a PQ memo envelope with an ML-KEM decapsulation key.
// `recipient_ek` is the recipient's own encapsulation key; it is bound into the
// KDF context. Returns the plaintext. Fail-closed: throws fc::exception on any
// failure (wrong key, corrupted ciphertext, checksum mismatch). Never falls
// back to classical encryption.
// For hybrid mode, provide the recipient's classical secp256k1 memo private key
// and the sender's ephemeral classical public key (extracted from envelope).
std::vector<char> pq_memo_decrypt(
   const fc::mlkem_decapsulation_key& dk,
   const fc::mlkem_encapsulation_key& recipient_ek,
   const pq_memo_envelope& envelope,
   bool hybrid = false,
   const fc::optional<fc::ecc::private_key>& recipient_classical_priv = fc::optional<fc::ecc::private_key>() );

// Compute key_id = SHA-384(tag || public key bytes)[0:32] for a PQ public key (BSIP-151).
fc::sha256 pq_key_id( const pq_public_key_type& key );

} } // namespace graphene::protocol
