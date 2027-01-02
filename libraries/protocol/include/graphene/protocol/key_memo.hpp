#pragma once
/*
 * Copyright (c) 2025 Contributors to the BitShares PQC Build Space
 *
 * The MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/*
 * FS-1A — key_memo_data container (BTS-KA-1 Fork 3, universal memo).
 *
 * Canonical flat wire layout (byte-identical across C++ / JS / Python):
 *
 *   version (1 B, 0x01)        || 1
 *   recipient_kem (1569 B)     || tag(1) + ML-KEM-1024 EK (1568 B)
 *   sender_ek (1568 B)         || ephemeral ML-KEM-1024 encapsulation key
 *   kem_ct   (1568 B)          || ML-KEM-1024 ciphertext to recipient_kem
 *   nonce    (12 B)            || AES-256-GCM nonce
 *   aead_ct  (var B)           || AES-256-GCM(ciphertext || 16-byte tag)
 *
 * recipient_kem serializes as pq_kem_key_type (tag byte + 1568 bytes,
 * exact-size, no length prefix). sender_ek, kem_ct, aead_ct are raw byte
 * vectors serialized with a 4-byte fc length prefix (standard fc::raw
 * vector encoding). nonce is a fixed 12-byte array.
 *
 * Consensus binding rule (enforced in each op's validate()/evaluator):
 *   for hash recipients (to: bytes(20)), pq_key_hash(recipient_kem) == op.to
 *   when memo is present. For op 128 (has to_key), recipient_kem MUST equal
 *   to_key's KEM component.
 */

#include <graphene/protocol/types.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace graphene { namespace protocol {

// Consensus maximum plaintext size for a key memo AEAD payload. Bounds
// fee-per-kbyte griefing via memo stuffing (FS-1 §5).
static constexpr size_t KEY_MEMO_MAX_PLAINTEXT = 512;

/*
 * key_memo_data — self-contained memo for key-hash and stealth recipients.
 *
 * No op needs a new recipient-key field: the recipient's full KEM key rides
 * in the memo itself. The binding assert ties recipient_kem to op.to so a
 * memo cannot be misdelivered to a different key hash.
 */
struct key_memo_data
{
   static constexpr uint8_t version = 1;

   uint8_t                version_byte = version;   // always 1
   pq_kem_key_type        recipient_kem;            // recipient's ML-KEM-1024 ek
   std::vector<char>      sender_ek;                // 1568 B ephemeral KEM ek
   std::vector<char>      kem_ct;                   // 1568 B KEM ciphertext
   std::array<unsigned char, 12> nonce;             // AES-256-GCM nonce
   std::vector<char>      aead_ct;                  // AES-256-GCM(ct || tag)

   key_memo_data() = default;

   /// Serialize to the canonical flat payload shared with JS/Python SDKs.
   std::vector<char> serialize() const;

   /// Parse a canonical flat payload. Throws on any size or version error.
   static key_memo_data parse( const std::vector<char>& payload );

   /// Consensus validation: version == 1, kem_ct/sender_ek are 1568 B,
   /// nonce is 12 B, aead_ct non-empty, plaintext bound respected.
   void validate() const;

   bool operator==( const key_memo_data& o ) const
   {
      return version_byte == o.version_byte &&
             recipient_kem == o.recipient_kem &&
             sender_ek == o.sender_ek &&
             kem_ct == o.kem_ct &&
             nonce == o.nonce &&
             aead_ct == o.aead_ct;
   }
   bool operator!=( const key_memo_data& o ) const { return !(*this == o); }
};

// Compute key hash = SHA-384([tag][data])[:20] for binding assert.
pq_key_hash_type key_memo_key_hash( const pq_kem_key_type& kem );

} } // graphene::protocol

FC_REFLECT( graphene::protocol::key_memo_data,
   (version_byte)(recipient_kem)(sender_ek)(kem_ct)(nonce)(aead_ct) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_memo_data )
