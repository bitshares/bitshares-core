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
    * @brief Cancel a pending authority change (BSIP PQ-C section 3)
    * @ingroup operations
    *
    * Authorised by the current owner authority of the account.
    */
   struct pending_change_cancel_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset                            fee;
      account_id_type                  account;
      pending_authority_change_id_type change;
      extensions_type                  extensions;

      account_id_type fee_payer()const { return account; }
      void            validate()const override;

      void get_required_active_authorities( flat_set<account_id_type>& )const {}
      void get_required_owner_authorities( flat_set<account_id_type>& a )const { a.insert( account ); }
   };

   /**
    * @brief A pending authority change became due (BSIP PQ-C section 3)
    * @ingroup operations
    * @note This is a virtual operation. If success is true, the delayed operation precedes it as a
    *       virtual operation.
    */
   struct pending_change_executed_operation : public base_operation
   {
      struct fee_params_t {};

      asset                            fee;      ///< Only for compatibility, unused
      account_id_type                  account;
      pending_authority_change_id_type change;
      bool                             success = false;  ///< false if the operation failed when due

      account_id_type fee_payer()const { return account; }
      void            validate()const override { FC_ASSERT( !"virtual operation" ); }

      /// This is a virtual operation; there is no fee
      share_type      calculate_fee(const fee_params_t&)const { return 0; }
   };

} } // graphene::protocol

FC_REFLECT( graphene::protocol::pending_change_cancel_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::pending_change_executed_operation::fee_params_t, ) // VIRTUAL
FC_REFLECT( graphene::protocol::pending_change_cancel_operation, (fee)(account)(change)(extensions) )
FC_REFLECT( graphene::protocol::pending_change_executed_operation, (fee)(account)(change)(success) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_cancel_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_cancel_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_executed_operation )
