/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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
#include <graphene/protocol/asset.hpp>
#include <graphene/protocol/chain_parameters.hpp>

namespace graphene { namespace protocol { 

   /**
    * @brief Create a committee_member object, as a bid to hold a committee_member seat on the network.
    * @ingroup operations
    *
    * Accounts which wish to become committee_members may use this operation to create a committee_member object
    * which stakeholders may vote on to approve its position as a committee_member.
    */
   struct committee_member_create_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 5000 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset                                 fee;
      /// The account which owns the committee_member. This account pays the fee for this operation.
      account_id_type                       committee_member_account;
      string                                url;

      account_id_type fee_payer()const { return committee_member_account; }
      void            validate()const;
   };

   /**
    * @brief Update a committee_member object.
    * @ingroup operations
    *
    * Currently the only field which can be updated is the `url`
    * field.
    */
   struct committee_member_update_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 20 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset                                 fee;
      /// The committee member to update.
      committee_member_id_type              committee_member;
      /// The account which owns the committee_member. This account pays the fee for this operation.
      account_id_type                       committee_member_account;
      optional< string >                    new_url;

      account_id_type fee_payer()const { return committee_member_account; }
      void            validate()const;
   };

   /**
    * @brief Used by committee_members to update the global parameters of the blockchain.
    * @ingroup operations
    *
    * This operation allows the committee_members to update the global parameters on the blockchain.
    * These control various tunable aspects of the chain, including block and maintenance intervals,
    * maximum data sizes, the fees charged by the network, etc.
    *
    * This operation may only be used in a proposed transaction, and a proposed transaction which contains this
    * operation must have a review period specified in the current global parameters before it may be accepted.
    */
   struct committee_member_update_global_parameters_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset             fee;
      chain_parameters  new_parameters;

      account_id_type fee_payer()const { return account_id_type(); }
      void            validate()const;
   };

   /// TODO: committee_member_resign_operation : public base_operation

/**
 * @brief Emergency sunset acceleration vote by committee members.
 * @ingroup operations
 *
 * Allows the committee to vote to accelerate the legacy sunset date.
 * Requires 2/3 supermajority of active committee members to pass.
 * Once passed, the sunset date is moved to the specified block number.
 * This operation can only be used in a proposed transaction.
 */
struct committee_member_emergency_sunset_operation : public base_operation
{
   struct fee_params_t { uint64_t fee = GRAPHENE_BLOCKCHAIN_PRECISION; };

   asset              fee;
   uint32_t           new_sunset_block;  // Block number to accelerate sunset to
   string             justification;      // Human-readable justification

   account_id_type fee_payer()const { return account_id_type(); }
   void            validate()const;
};

} } // graphene::protocol

FC_REFLECT( graphene::protocol::committee_member_create_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::committee_member_update_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::committee_member_update_global_parameters_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::committee_member_emergency_sunset_operation::fee_params_t, (fee) )

FC_REFLECT( graphene::protocol::committee_member_create_operation,
            (fee)(committee_member_account)(url) )
FC_REFLECT( graphene::protocol::committee_member_update_operation,
            (fee)(committee_member)(committee_member_account)(new_url) )
FC_REFLECT( graphene::protocol::committee_member_update_global_parameters_operation, (fee)(new_parameters) )
FC_REFLECT( graphene::protocol::committee_member_emergency_sunset_operation,
            (fee)(new_sunset_block)(justification) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_create_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_update_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION(
   graphene::protocol::committee_member_update_global_parameters_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_emergency_sunset_operation::fee_params_t )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_create_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_update_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_update_global_parameters_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::committee_member_emergency_sunset_operation )
