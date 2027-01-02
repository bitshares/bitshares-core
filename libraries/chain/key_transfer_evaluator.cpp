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
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/key_memo.hpp>
#include <fc/exception/exception.hpp>

namespace graphene { namespace chain {

void_result key_transfer_evaluator::do_evaluate(const key_transfer_operation& op)
{
   database& d = db();

   // Fork 3 gate: reject before activation or when latch is not set
   FC_ASSERT( d.head_block_time() >= HARDFORK_BTS_KA_1_TIME,
              "key_transfer operations disabled before Fork 3 activation" );
   FC_ASSERT( d.get_global_properties().parameters.get_pq_key_addressing_active(),
              "pq_key_addressing_active latch must be set for key_transfer" );

   FC_ASSERT( op.amount.amount > 0, "key_transfer amount must be positive" );
   FC_ASSERT( op.fee.amount >= 0, "key_transfer fee must be non-negative" );
   FC_ASSERT( !op.to_key_hash.is_null(), "key_transfer to_key_hash must not be null" );

   // Memo, if present, MUST have zeroed classical from/to keys (PQ-only path).
   // The payload travels in pq_ciphertext, not classical ECIES fields.
   if ( op.memo.valid() )
   {
      FC_ASSERT( op.memo->from == public_key_type(),
                 "key_transfer memo classical from key must be zeroed (PQ-only path)" );
      FC_ASSERT( op.memo->to == public_key_type(),
                 "key_transfer memo classical to key must be zeroed (PQ-only path)" );
   }

   // FS-1A binding assert: key_memo recipient_kem must hash to op.to_key_hash
   if ( op.key_memo.valid() )
   {
      FC_ASSERT( key_memo_key_hash( op.key_memo->recipient_kem ) == op.to_key_hash,
                 "key_transfer key_memo recipient_kem must bind to to_key_hash" );
   }

   return {};
}

void_result key_transfer_evaluator::do_apply(const key_transfer_operation& op)
{
   database& d = db();

   // Debit sender (fee already deducted by pay_fee() in base class; deduct amount now)
   d.adjust_balance( op.from, -op.amount );

   // Look up existing key_balance_object for (owner_hash, asset_id)
   auto& idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto itr = idx.find( boost::make_tuple( op.to_key_hash, op.amount.asset_id ) );

   bool created_new = false;
   if ( itr != idx.end() )
   {
      // Merge-on-credit: credit existing object, never create a second
      d.modify( *itr, [&]( key_balance_object& kbo ) {
         kbo.balance += op.amount;
         kbo.last_update = d.head_block_time();
      } );
   }
   else
   {
      // Create new key_balance_object
      created_new = true;
      d.create<key_balance_object>( [&]( key_balance_object& kbo ) {
         kbo.owner_hash = op.to_key_hash;
         kbo.balance = op.amount;
         kbo.last_update = d.head_block_time();
      } );
   }

   // key_balance_create_fee is contextual: charged only when a new object is
   // created (calculate_fee returns base fee without it; the evaluator adds it
   // here, mirroring how transfer reports memo bytes for contextual fees).
   if ( created_new )
   {
      const auto& current_fees = d.current_fee_schedule();
      const auto& kt_params = current_fees.get<key_transfer_operation>();
      d.adjust_balance( op.from, -asset( kt_params.key_balance_create_fee ) );
   }

   return {};
}

} } // graphene::chain
