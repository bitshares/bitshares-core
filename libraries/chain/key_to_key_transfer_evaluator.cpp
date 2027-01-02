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

#include <graphene/chain/key_to_key_transfer_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/key_memo.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>

namespace graphene { namespace chain {

void_result key_to_key_transfer_evaluator::do_evaluate(const key_to_key_transfer_operation& op)
{
   database& d = db();

   // Fork 3 gate: reject before activation or when latch is not set
   FC_ASSERT( d.head_block_time() >= HARDFORK_BTS_KA_1_TIME,
              "key_to_key_transfer operations disabled before Fork 3 activation" );
   FC_ASSERT( d.get_global_properties().parameters.get_pq_key_addressing_active(),
              "pq_key_addressing_active latch must be set for key_to_key_transfer" );

   // Validate amounts
   FC_ASSERT( op.amount > 0, "key_to_key_transfer amount must be positive" );
   FC_ASSERT( op.fee.amount >= 0, "key_to_key_transfer fee must be non-negative" );

   // Validate sender key hash is not null
   FC_ASSERT( !op.from.is_null(), "key_to_key_transfer from key hash must not be null" );
   FC_ASSERT( !op.to.is_null(), "key_to_key_transfer to key hash must not be null" );

   // Validate sender PQ key is ML-DSA-87
   FC_ASSERT( op.from_key.which() == 0,
              "key_to_key_transfer from_key must be ML-DSA-87 (tag 0)" );

   // Validate that from_key hash matches from key hash
   const pq_key_hash_type expected_from_hash =
      pq_key_hash_raw( op.from_key.which(), op.from_key.data() );
   FC_ASSERT( op.from == expected_from_hash,
              "key_to_key_transfer from key hash does not match from_key" );

   // Validate nonce: sender's key balance object must exist with matching nonce
   const auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto from_itr = kbo_idx.find( boost::make_tuple( op.from, op.fee.asset_id ) );
   FC_ASSERT( from_itr != kbo_idx.end(),
              "key_to_key_transfer sender has no key_balance_object for asset ${a}",
              ("a", op.fee.asset_id) );
   FC_ASSERT( from_itr->kdf_nonce == op.from_nonce,
              "key_to_key_transfer nonce mismatch: expected ${e}, got ${g}",
              ("e", from_itr->kdf_nonce)("g", op.from_nonce) );

   // Validate sender has sufficient balance for amount + fee
   FC_ASSERT( from_itr->balance.amount >= op.amount + op.fee.amount,
              "key_to_key_transfer insufficient balance: have ${h}, need ${n}",
              ("h", from_itr->balance.amount)("n", op.amount + op.fee.amount) );

   // Verify ML-DSA-87 signature over canonical message (ML-DSA hashes internally)
   // Canonical message: "BTS-PQ-K2K/v1" || from || to || amount || fee.asset_id || fee.amount || from_nonce
   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2K/v1")) +
                      fc::raw::pack_size(op.from) +
                      fc::raw::pack_size(op.to) +
                      fc::raw::pack_size(op.amount) +
                      fc::raw::pack_size(op.fee.asset_id) +
                      fc::raw::pack_size(op.fee.amount) +
                      fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2K/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.to);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);

   fc::mldsa87_public_key pk( op.from_key.data() );
   FC_ASSERT( fc::mldsa87_verify( pk, msg_buf, op.signature ),
              "key_to_key_transfer signature verification failed" );

   // FS-1A binding assert: key_memo recipient_kem must hash to op.to
   if ( op.key_memo.valid() )
   {
      FC_ASSERT( key_memo_key_hash( op.key_memo->recipient_kem ) == op.to,
                 "key_to_key_transfer key_memo recipient_kem must bind to to" );
   }

   return {};
}

void_result key_to_key_transfer_evaluator::do_apply(const key_to_key_transfer_operation& op)
{
   database& d = db();

   // Credit TEMP_ACCOUNT with fee first; the evaluator framework debits it
   // after do_apply() via db_adjust_balance(fee_payer, -fee). Net zero on
   // TEMP_ACCOUNT. The fee is actually paid from the sender's kbo below.
   d.adjust_balance( op.fee_payer(), op.fee );

   // Look up sender key balance object
   auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto from_itr = kbo_idx.find( boost::make_tuple( op.from, op.fee.asset_id ) );
   FC_ASSERT( from_itr != kbo_idx.end(),
              "key_to_key_transfer sender key_balance_object not found" );

   // Debit sender: amount + fee, increment nonce
   d.modify( *from_itr, [&]( key_balance_object& kbo ) {
      kbo.balance.amount -= op.amount + op.fee.amount;
      kbo.last_update = d.head_block_time();
      kbo.kdf_nonce += 1;
   } );

   // Look up or create receiver key balance object
   auto to_itr = kbo_idx.find( boost::make_tuple( op.to, op.fee.asset_id ) );
   if ( to_itr != kbo_idx.end() )
   {
      // Credit existing object
      d.modify( *to_itr, [&]( key_balance_object& kbo ) {
         kbo.balance.amount += op.amount;
         kbo.last_update = d.head_block_time();
      } );
   }
   else
   {
      // Create new key_balance_object
      d.create<key_balance_object>( [&]( key_balance_object& kbo ) {
         kbo.owner_hash = op.to;
         kbo.balance = asset( op.amount, op.fee.asset_id );
         kbo.last_update = d.head_block_time();
         kbo.kdf_nonce = 0;
      } );
   }

   // Fee is protocol-retained (burned) - already deducted from sender above
   // No separate fee deduction needed since we included fee in the debit

   return {};
}

} } // graphene::chain
