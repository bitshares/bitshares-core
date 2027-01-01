#pragma once

#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/key_balance_object.hpp>
#include <graphene/chain/evaluator.hpp>
#include <graphene/chain/exceptions.hpp>

namespace graphene { namespace chain {

   /**
    * BTS-KA-1 Extension Operation 128 Evaluator: blind_to_key_transfer_evaluator
    *
    * stealth blind input → PQ key hash. Consume stealth blind inputs (via the
    * existing stealth_spend_input structure with recovery proofs), credit
    * receiver's key_balance_object. No account_id is involved anywhere.
    *
    * Requires pq_key_addressing_active latch (Fork 3).
    */
   class blind_to_key_transfer_evaluator : public evaluator<blind_to_key_transfer_evaluator>
   {
   public:
      typedef blind_to_key_transfer_operation operation_type;

      void_result do_evaluate(const blind_to_key_transfer_operation& op);
      void_result do_apply(const blind_to_key_transfer_operation& op);
   };

} } // graphene::chain
