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

#include <graphene/protocol/key_sidechain.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/exception/exception.hpp>

namespace graphene { namespace protocol {

share_type key_to_key_transfer_operation::calculate_fee( const fee_params_t& k ) const
{
   // Flat fee only (no per-kbyte field on fee_params_t).
   return k.fee;
}

void key_to_key_transfer_operation::validate() const
{
   FC_ASSERT( fee.amount >= 0, "key_to_key_transfer fee must be non-negative" );
   FC_ASSERT( amount.value > 0, "key_to_key_transfer amount must be positive" );
   FC_ASSERT( !from.is_null(), "key_to_key_transfer from key hash must not be null" );
   FC_ASSERT( !to.is_null(), "key_to_key_transfer to key hash must not be null" );
   FC_ASSERT( from_key.which() == 0,
              "key_to_key_transfer from_key must be ML-DSA-87 (tag 0)" );
   const pq_key_hash_type expected_from_hash =
      pq_key_hash_raw( from_key.which(), from_key.data() );
   FC_ASSERT( from == expected_from_hash,
              "key_to_key_transfer from key hash does not match from_key" );
}

share_type key_to_blind_transfer_operation::calculate_fee( const fee_params_t& k ) const
{
   // Flat fee + per-output charge.
   return k.fee + ( k.price_per_output * outputs.size() );
}

void key_to_blind_transfer_operation::validate() const
{
   FC_ASSERT( fee.amount >= 0, "key_to_blind_transfer fee must be non-negative" );
   FC_ASSERT( amount.amount > 0, "key_to_blind_transfer amount must be positive" );
   FC_ASSERT( !from.is_null(), "key_to_blind_transfer from key hash must not be null" );
   FC_ASSERT( from_key.which() == 0,
              "key_to_blind_transfer from_key must be ML-DSA-87 (tag 0)" );
   const pq_key_hash_type expected_from_hash =
      pq_key_hash_raw( from_key.which(), from_key.data() );
   FC_ASSERT( from == expected_from_hash,
              "key_to_blind_transfer from key hash does not match from_key" );
   FC_ASSERT( !outputs.empty(), "key_to_blind_transfer must have at least one output" );
}

share_type blind_to_key_transfer_operation::calculate_fee( const fee_params_t& k ) const
{
   // Flat fee + per-input charge.
   return k.fee + ( k.price_per_input * inputs.size() );
}

void blind_to_key_transfer_operation::validate() const
{
   FC_ASSERT( fee.amount >= 0, "blind_to_key_transfer fee must be non-negative" );
   FC_ASSERT( amount.value > 0, "blind_to_key_transfer amount must be positive" );
   FC_ASSERT( to_key.which() == 0,
              "blind_to_key_transfer to_key must be ML-DSA-87 (tag 0)" );
   const pq_key_hash_type expected_to_hash =
      pq_key_hash_raw( to_key.which(), to_key.data() );
   FC_ASSERT( to == expected_to_hash,
              "blind_to_key_transfer to key hash does not match to_key" );
   FC_ASSERT( !inputs.empty(), "blind_to_key_transfer must have at least one input" );
}

share_type key_to_account_transfer_operation::calculate_fee( const fee_params_t& k ) const
{
   // Flat fee only.
   return k.fee;
}

void key_to_account_transfer_operation::validate() const
{
   FC_ASSERT( fee.amount >= 0, "key_to_account_transfer fee must be non-negative" );
   FC_ASSERT( amount.value > 0, "key_to_account_transfer amount must be positive" );
   FC_ASSERT( !from.is_null(), "key_to_account_transfer from key hash must not be null" );
   FC_ASSERT( from_key.which() == 0,
              "key_to_account_transfer from_key must be ML-DSA-87 (tag 0)" );
   const pq_key_hash_type expected_from_hash =
      pq_key_hash_raw( from_key.which(), from_key.data() );
   FC_ASSERT( from == expected_from_hash,
              "key_to_account_transfer from key hash does not match from_key" );
   FC_ASSERT( to != account_id_type(), "key_to_account_transfer destination account must not be null" );
}

} } // graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_key_transfer_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_blind_transfer_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::blind_to_key_transfer_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_account_transfer_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_key_transfer_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_blind_transfer_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::blind_to_key_transfer_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_account_transfer_operation )
