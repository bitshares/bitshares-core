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
    * BTS-KA-1 Operation 81 Evaluator: key_transfer_evaluator
    *
    * Sender pays an amount of an asset to a 20-byte PQ key hash. No account is
    * created; the chain lazily creates or credits exactly one key_balance_object
    * per (key hash, asset) pair. Merge-on-credit invariant.
    *
    * Requires Fork 3 gate (pq_key_addressing_active latch + HARDFORK_BTS_KA_1_TIME).
    */
   class key_transfer_evaluator : public evaluator<key_transfer_evaluator>
   {
   public:
      typedef key_transfer_operation operation_type;

      void_result do_evaluate(const key_transfer_operation& op);
      void_result do_apply(const key_transfer_operation& op);
   };

} } // graphene::chain
