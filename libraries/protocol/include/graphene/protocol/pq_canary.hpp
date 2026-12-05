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
#include <graphene/protocol/pq.hpp>

namespace graphene { namespace protocol {

   /**
    * @brief A canary account authorised an applied operation (BSIP PQ-B section 5.3)
    * @ingroup operations
    * @note This is a virtual operation. The effect (disabling the scheme, or the emergency ECDSA
    *       sunset for the secp256k1 canary) applies at effective_block_num.
    */
   struct canary_triggered_operation : public base_operation
   {
      struct fee_params_t {};

      asset               fee;                     ///< Only for compatibility, unused
      uint8_t             canary = 0;              ///< fc::pq scheme id, or pq_canary_secp256k1
      account_id_type     canary_account;
      transaction_id_type trx_id;                  ///< the claiming transaction
      uint32_t            effective_block_num = 0;

      account_id_type fee_payer()const { return canary_account; }
      void            validate()const override { FC_ASSERT( !"virtual operation" ); }

      /// This is a virtual operation; there is no fee
      share_type      calculate_fee(const fee_params_t&)const { return 0; }
   };

} } // graphene::protocol

FC_REFLECT( graphene::protocol::canary_triggered_operation::fee_params_t, ) // VIRTUAL
FC_REFLECT( graphene::protocol::canary_triggered_operation,
            (fee)(canary)(canary_account)(trx_id)(effective_block_num) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::canary_triggered_operation )
