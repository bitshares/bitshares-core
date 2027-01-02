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

#include <graphene/chain/key_claim_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/exception/exception.hpp>

#include <set>

namespace graphene { namespace chain {

void_result key_claim_evaluator::do_evaluate(const key_claim_operation& op)
{
   database& d = db();

   // Fork 3 gate: reject before activation or when latch is not set
   FC_ASSERT( d.head_block_time() >= HARDFORK_BTS_KA_1_TIME,
              "key_claim operations disabled before Fork 3 activation" );
   FC_ASSERT( d.get_global_properties().parameters.get_pq_key_addressing_active(),
              "pq_key_addressing_active latch must be set for key_claim" );

   FC_ASSERT( op.fee.amount == 0, "key_claim fee must be zero" );
   FC_ASSERT( !op.balances_to_claim.empty(), "key_claim balances_to_claim must be non-empty" );

   // Compute the expected owner hash from the raw PQ key being claimed
   const pq_key_hash_type expected_owner_hash =
      pq_key_hash_raw( op.balance_owner_key.which(), op.balance_owner_key.data() );

   // All claimed balances must exist, belong to this PQ key, and be unique
   std::set<key_balance_id_type> seen;
   for ( const auto& bid : op.balances_to_claim )
   {
      FC_ASSERT( seen.insert( bid ).second, "key_claim duplicate balance id: ${id}", ("id", bid) );

      const key_balance_object& kbo = bid(d);
      FC_ASSERT( kbo.owner_hash == expected_owner_hash,
                 "key_claim balance owner hash mismatch: balance ${id} is owned by a different PQ key",
                 ("id", bid) );
   }

   return {};
}

void_result key_claim_evaluator::do_apply(const key_claim_operation& op)
{
   database& d = db();

   // Compute the expected owner hash from the raw PQ key being claimed
   const pq_key_hash_type expected_owner_hash =
      pq_key_hash_raw( op.balance_owner_key.which(), op.balance_owner_key.data() );

   for ( const auto& bid : op.balances_to_claim )
   {
      const key_balance_object& kbo = bid(d);
      FC_ASSERT( kbo.owner_hash == expected_owner_hash,
                 "key_claim balance owner hash mismatch: balance ${id} is owned by a different PQ key",
                 ("id", bid) );

      // Credit the deposit account with the full balance
      d.adjust_balance( op.deposit_to_account, kbo.balance );

      // Remove the key_balance_object (full-claim semantics)
      d.remove( kbo );
   }

   return {};
}

} } // graphene::chain
