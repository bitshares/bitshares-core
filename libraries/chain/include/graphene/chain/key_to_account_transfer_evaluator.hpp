#pragma once

#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/key_balance_object.hpp>
#include <graphene/chain/evaluator.hpp>
#include <graphene/chain/exceptions.hpp>

namespace graphene { namespace chain {

   /**
    * BTS-KA-1 Extension Operation 129 Evaluator: key_to_account_transfer_evaluator
    *
    * PQ key hash → named account. Debit sender's key_balance_object, credit
    * a named account's balance. Partial amounts supported (unlike key_claim
    * which is a full sweep). No custodian required.
    *
    * Requires pq_key_addressing_active latch (Fork 3).
    */
   class key_to_account_transfer_evaluator : public evaluator<key_to_account_transfer_evaluator>
   {
   public:
      typedef key_to_account_transfer_operation operation_type;

      void_result do_evaluate(const key_to_account_transfer_operation& op);
      void_result do_apply(const key_to_account_transfer_operation& op);
   };

} } // graphene::chain
