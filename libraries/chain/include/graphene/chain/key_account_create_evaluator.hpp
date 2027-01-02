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

#pragma once

#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/key_transfer.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/key_balance_object.hpp>
#include <graphene/chain/evaluator.hpp>
#include <graphene/chain/exceptions.hpp>

namespace graphene { namespace chain {

   /**
    * BTS-KA-1 Operation 83 Evaluator: key_account_create_evaluator
    *
    * The holder atomically purchases the name attribute: registers a chosen name
    * under the existing name rules, materializes a new account (the chain-assigned
    * account_id is created here — both account_name and account_id are attributes
    * purchased at this moment), binds owner/active authority to the PQ key, sweeps
    * all key balances of that key into the new account, and pays the name fee
    * either from the swept core balance or from an optional fee_paying_account.
    *
    * Requires Fork 3 gate (pq_key_addressing_active latch + HARDFORK_BTS_KA_1_TIME).
    */
   class key_account_create_evaluator : public evaluator<key_account_create_evaluator>
   {
   public:
      typedef key_account_create_operation operation_type;

      void_result do_evaluate(const key_account_create_operation& op);
      object_id_type do_apply(const key_account_create_operation& op);
   };

} } // graphene::chain
