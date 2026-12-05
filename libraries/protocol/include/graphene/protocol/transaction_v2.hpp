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

/**
 * v2 transactions (BSIP PQ-A section 4), protocol layer only.
 *
 * - Signatures are segregated: the transaction id is the hash of the transaction without
 *   signatures (as for v1, transaction::id()).
 * - The signature digest is SHA-256( chain_id || "BTS-TX/v2" || pack(transaction) ). The
 *   domain string keeps v1 and v2 signatures apart: a v1 signature never verifies as v2 and
 *   vice versa.
 * - Each entry is either a compact ECDSA signature (key recovered as today) or a pq_signature
 *   (provides the commitment of its key). The provided keys feed the unchanged
 *   graphene::protocol::verify_authority.
 *
 * Not yet wired into blocks, the database, the P2P layer or the APIs.
 */

#include <graphene/protocol/pq.hpp>
#include <graphene/protocol/transaction.hpp>

namespace graphene { namespace protocol {

   typedef fc::static_variant< signature_type, pq_signature > any_signature;

   /// Limits for collecting the keys of a v2 transaction, from pq_chain_options.
   struct v2_signature_limits
   {
      uint16_t          max_pq_signatures = 16;
      uint32_t          max_signature_bytes = 65536;
      flat_set<uint8_t> disabled_pq_schemes;

      static v2_signature_limits from_options( const fc::optional<pq_chain_options>& o );
   };

   class signed_transaction_v2 : public transaction
   {
   public:
      signed_transaction_v2() = default;
      explicit signed_transaction_v2( const transaction& trx ) : transaction( trx ) {}

      vector<any_signature> signatures;

      /// SHA-256( chain_id || "BTS-TX/v2" || pack(transaction) )
      digest_type sig_digest_v2( const chain_id_type& chain_id )const;

      /// Appends an ECDSA signature over the v2 digest.
      void sign( const private_key_type& key, const chain_id_type& chain_id );
      /// Appends a post-quantum signature over the v2 digest.
      void sign( const fc::pq::private_key& key, const chain_id_type& chain_id );

      /// Serialized size of all signatures.
      uint64_t signature_bytes()const;

      /// Number of post-quantum signatures per scheme, for pq_signature_fee().
      std::map<fc::pq::scheme, uint32_t> pq_signatures_per_scheme()const;

      /**
       * Keys provided by the signatures. Checks, in this order: signature count and size
       * limits, structure, no disabled scheme (a signature of a disabled scheme makes the
       * transaction invalid instead of silently providing nothing, PQ-B section 1), then
       * ECDSA recovery, then ML-DSA, then SLH-DSA verification (cheap before expensive).
       * Throws tx_duplicate_sig for a key provided twice and tx_irrelevant_sig for a
       * post-quantum signature that does not verify.
       */
      flat_set<public_key_type> get_signature_keys( const chain_id_type& chain_id,
                                                    const v2_signature_limits& limits )const;

      /// get_signature_keys() followed by the unchanged authority check.
      void verify_authority( const chain_id_type& chain_id, const v2_signature_limits& limits,
                             const std::function<const authority*(account_id_type)>& get_active,
                             const std::function<const authority*(account_id_type)>& get_owner,
                             const custom_authority_lookup& get_custom,
                             bool allow_non_immediate_owner,
                             bool ignore_custom_operation_required_auths,
                             uint32_t max_recursion = GRAPHENE_MAX_SIG_CHECK_DEPTH )const;
   };

} } // graphene::protocol

FC_REFLECT_DERIVED( graphene::protocol::signed_transaction_v2, (graphene::protocol::transaction), (signatures) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::signed_transaction_v2 )
