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
// BTS-PQ-1 Task 3.1: PQ Memo Format
//
// pq_memo_envelope: fail-closed post-quantum memo encryption envelope.
//
// Wire layout:
//   version (1 byte) || recipient_key_id (32 B) || sender_key_id (32 B) ||
//   KEM_ct (1568 B) || nonce (12 B) || AEAD_ct (variable)
//
// Encryption:
//   1. Generate ephemeral ML-KEM-1024 keypair
//   2. Encapsulate to recipient's ML-KEM encapsulation key -> shared secret
//   3. Derive AES-256-GCM key: SHA-384(shared_secret || "BTS-PQ-MEMO/v1")[0:32]
//   4. Encrypt memo with AES-256-GCM (nonce 12 B, tag 16 B)
//   5. Pack envelope
//
// Decryption:
//   1. Decapsulate KEM_ct with recipient's ML-KEM decapsulation key -> shared secret
//   2. Derive same AES key, decrypt AEAD_ct -> plaintext
//   3. Fail-closed: any error throws exception, never falls back to classical
//------------------------------------------------------------------------------
struct pq_memo_envelope
{
   static constexpr uint8_t version = 1;

   uint8_t  version_byte = version;   // always 1
   fc::sha256 recipient_key_id;       // SHA-256(recipient PQ public key)
   fc::sha256 sender_key_id;          // SHA-256(sender PQ public key)
   std::vector<char> kem_ct;          // ML-KEM-1024 ciphertext (1568 B)
   std::array<unsigned char, 12> nonce; // AES-256-GCM nonce
   std::vector<char> aead_ct;         // AES-256-GCM ciphertext + tag

   pq_memo_envelope() = default;

   bool operator==( const pq_memo_envelope& o ) const
   {
      return version_byte == o.version_byte &&
             recipient_key_id == o.recipient_key_id &&
             sender_key_id == o.sender_key_id &&
             kem_ct == o.kem_ct &&
             nonce == o.nonce &&
             aead_ct == o.aead_ct;
   }
   bool operator!=( const pq_memo_envelope& o ) const { return !(*this == o); }
};

// Encrypt a memo for a recipient with an ML-KEM encapsulation key.
// Returns a pq_memo_envelope that only the recipient can decrypt.
// Fail-closed: throws fc::exception on any encryption failure.
pq_memo_envelope pq_memo_encrypt(
   const fc::mlkem_encapsulation_key& recipient_ek,
   const fc::ecc::public_key& sender_pq_key,
   const std::vector<char>& plaintext );

// Decrypt a PQ memo envelope with an ML-KEM decapsulation key.
// Returns the plaintext. Fail-closed: throws fc::exception on any failure
// (wrong key, corrupted ciphertext, etc.). Never falls back to classical.
std::vector<char> pq_memo_decrypt(
   const fc::mlkem_decapsulation_key& dk,
   const pq_memo_envelope& envelope );

// Compute key_id = SHA-256(public key bytes)
fc::sha256 pq_key_id( const std::vector<char>& public_key_bytes );

} } // graphene::protocol

FC_REFLECT( graphene::protocol::pq_memo_envelope,
   (version_byte)(recipient_key_id)(sender_key_id)(kem_ct)(nonce)(aead_ct) )
