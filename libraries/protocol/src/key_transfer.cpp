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
#include <graphene/protocol/key_transfer.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>

#include <set>
#include <algorithm>

namespace graphene { namespace protocol {

void key_transfer_operation::validate() const
{
   FC_ASSERT( amount.amount > 0, "key_transfer amount must be positive" );
   FC_ASSERT( fee.amount >= 0, "key_transfer fee must be non-negative" );
   FC_ASSERT( !to_key_hash.is_null(), "key_transfer to_key_hash must not be null" );

   // Memo, if present, MUST have zeroed classical from/to public keys.
   // The PQ-only path: payload travels in pq_ciphertext, not classical ECIES fields.
   if( memo.valid() )
   {
      FC_ASSERT( memo->from == public_key_type(),
                 "key_transfer memo classical from key must be zeroed (PQ-only path)" );
      FC_ASSERT( memo->to == public_key_type(),
                 "key_transfer memo classical to key must be zeroed (PQ-only path)" );
   }
}

share_type key_transfer_operation::calculate_fee(const fee_params_t& k) const
{
   // Base fee: flat fee + per-kbyte charge for serialized size.
   // key_balance_create_fee is added by the evaluator only when creating a new
   // key_balance_object (see BTS-KA-1 §4.3 / RK-4 TOCTOU note).
   auto size = fc::raw::pack_size(*this);
   return k.fee + (k.price_per_kbyte * (size / 1024 + (size % 1024 ? 1 : 0)));
}

void key_claim_operation::validate() const
{
   FC_ASSERT( !balances_to_claim.empty(), "key_claim balances_to_claim must be non-empty" );

   // All balance ids must be unique (stray ids = reject, not skip)
   std::set<key_balance_id_type> seen;
   for( const auto& id : balances_to_claim )
   {
      FC_ASSERT( seen.insert(id).second, "key_claim duplicate balance id: ${id}", ("id", id) );
   }
}

void key_account_create_operation::validate() const
{
   FC_ASSERT( !name.empty(), "key_account_create name must not be empty" );
}

share_type key_account_create_operation::calculate_fee(const fee_params_t& k) const
{
   // Name fee model mirrors account_create_operation: basic vs premium based on name,
   // plus per-kbyte charge. Price tier selection (basic vs premium) is done by the
   // evaluator using is_valid_name/is_cheap_name; here we return the base fee.
   auto size = fc::raw::pack_size(*this);
   return k.basic_fee + (k.price_per_kbyte * (size / 1024 + (size % 1024 ? 1 : 0)));
}

} } // graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_transfer_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_claim_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_account_create_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_transfer_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_claim_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_account_create_operation )
