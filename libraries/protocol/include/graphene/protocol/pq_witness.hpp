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

#include <graphene/protocol/base.hpp>

namespace graphene { namespace protocol {

   /**
    * @brief Set the post-quantum block signing keys of a witness (BSIP PQ-A section 5, HF-PQ1)
    * @ingroup operations
    *
    * The keys are commitments (PQ-A section 2): at most one per family. A witness with keys
    * must sign each block with all of them whose scheme is not disabled. An empty set removes
    * the keys. Like a change of the ECDSA signing key, this is delayed by 48 hours (PQ-C).
    */
   struct witness_update_pq_keys_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 20 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset                     fee;
      witness_id_type           witness;
      account_id_type           witness_account;   ///< owner of the witness, pays the fee
      flat_set<public_key_type> pq_signing_keys;
      extensions_type           extensions;

      account_id_type fee_payer()const { return witness_account; }
      void            validate()const override;
   };

} } // graphene::protocol

FC_REFLECT( graphene::protocol::witness_update_pq_keys_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::witness_update_pq_keys_operation,
            (fee)(witness)(witness_account)(pq_signing_keys)(extensions) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::witness_update_pq_keys_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::witness_update_pq_keys_operation )
