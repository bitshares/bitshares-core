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

#include <graphene/chain/key_transfer_evaluator.hpp>

namespace graphene { namespace chain {

// G18 stub: Fork 3 key_transfer evaluator is not yet operational.
// The full implementation (Fork 3 gate, pq_key_addressing_active latch,
// merge-on-credit key_balance_object logic) is G18 scope and not needed
// for G11 chain_test verification.
void_result key_transfer_evaluator::do_evaluate(const key_transfer_operation& op)
{
   FC_ASSERT( false, "key_transfer_evaluator: Fork 3 not active (G18 stub)" );
   return {};
}

void_result key_transfer_evaluator::do_apply(const key_transfer_operation& op)
{
   FC_ASSERT( false, "key_transfer_evaluator: Fork 3 not active (G18 stub)" );
   return {};
}

} } // graphene::chain
