/*
 * Copyright (c) 2026 BitShares contributors.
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
#pragma once
#pragma once

#include <graphene/protocol/types.hpp>

#include <fc/crypto/pq.hpp>

namespace graphene { namespace protocol {

   /// Hybrid memo key of an account (BSIP PQ-E section 1): ML-KEM-1024, optionally with
   /// secp256k1-ECDH (dropped at the ECDSA sunset). Set in account_options extensions.
   using memo_pq_key_type = fc::pq::hybrid::public_key;

   /// Consensus checks of a memo_pq_key: ML-KEM-1024 key passes the FIPS 203 modulus check,
   /// the optional ECDH key is a valid point.
   void validate_memo_pq_key( const memo_pq_key_type& key );

   /**
    * @brief Memo encrypted with the hybrid KEM (BSIP PQ-E section 3)
    *
    * @ref from and @ref to are the commitments (fc::pq::hybrid::public_key::commitment) of the
    * sender's and the recipient's memo_pq_key; @ref from is zero if the sender has no
    * memo_pq_key. Both are bound into the AES-256-GCM associated data together with the chain
    * id (see @ref memo_v2_aad). Unlike a v1 memo, only the recipient can decrypt it.
    */
   struct memo_data_v2
   {
      fc::sha256                        from;
      fc::sha256                        to;
      fc::pq::hybrid::sealed_message    message;

      /// Stateless checks: ML-KEM-1024 component present, recipient commitment set.
      void validate()const;
   };

   /// "BTS-MEMO-v2" || chain_id || from || to
   std::vector<char> memo_v2_aad( const chain_id_type& chain_id, const fc::sha256& from, const fc::sha256& to );

   /// Encrypts @p text for @p recipient. @p sender is the sender's memo_pq_key, if any.
   memo_data_v2 seal_memo_v2( const chain_id_type& chain_id, const fc::optional<memo_pq_key_type>& sender,
                              const memo_pq_key_type& recipient, const std::string& text );
   /// Decrypts a memo with the recipient's private key. Throws if the memo was modified or
   /// is not for this key.
   std::string open_memo_v2( const chain_id_type& chain_id, const fc::pq::hybrid::private_key& recipient,
                             const memo_data_v2& memo );

} } // graphene::protocol

namespace fc { namespace pq { namespace hybrid {
   // JSON form: hex of the canonical binary serialization (strictly validated when parsed)
   void to_variant( const public_key& var, fc::variant& vo, uint32_t max_depth );
   void from_variant( const fc::variant& var, public_key& vo, uint32_t max_depth );
   void to_variant( const sealed_message& var, fc::variant& vo, uint32_t max_depth );
   void from_variant( const fc::variant& var, sealed_message& vo, uint32_t max_depth );
} } }

FC_REFLECT( graphene::protocol::memo_data_v2, (from)(to)(message) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::memo_data_v2 )
