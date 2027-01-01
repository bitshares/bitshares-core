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

#include <graphene/chain/blind_to_key_transfer_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/stealth_object.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>

namespace graphene { namespace chain {

void_result blind_to_key_transfer_evaluator::do_evaluate(const blind_to_key_transfer_operation& op)
{
   database& d = db();

   // Fork 3 gate
   FC_ASSERT( d.head_block_time() >= HARDFORK_BTS_KA_1_TIME,
              "blind_to_key_transfer operations disabled before Fork 3 activation" );
   FC_ASSERT( d.get_global_properties().parameters.get_pq_key_addressing_active(),
              "pq_key_addressing_active latch must be set for blind_to_key_transfer" );

   // Validate amounts
   FC_ASSERT( !op.inputs.empty(), "blind_to_key_transfer must have at least one input" );
   FC_ASSERT( op.amount > 0, "blind_to_key_transfer amount must be positive" );
   FC_ASSERT( op.fee.amount >= 0, "blind_to_key_transfer fee must be non-negative" );

   // Validate receiver PQ key is ML-DSA-87
   FC_ASSERT( op.to_key.which() == 0,
              "blind_to_key_transfer to_key must be ML-DSA-87 (tag 0)" );

   // Validate that to_key hash matches to key hash
   const pq_key_hash_type expected_to_hash =
      pq_key_hash_raw( op.to_key.which(), op.to_key.data() );
   FC_ASSERT( op.to == expected_to_hash,
              "blind_to_key_transfer to key hash does not match to_key" );

   // Validate receiver nonce
   const auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto to_itr = kbo_idx.find( boost::make_tuple( op.to, op.fee.asset_id ) );
   if ( to_itr != kbo_idx.end() )
   {
      FC_ASSERT( to_itr->kdf_nonce == op.to_nonce,
                 "blind_to_key_transfer receiver nonce mismatch: expected ${e}, got ${g}",
                 ("e", to_itr->kdf_nonce)("g", op.to_nonce) );
   }

   // Validate each stealth input references an existing blinded_balance_object
   // and that key images are not already nullified
   const auto& nullifier_idx = d.get_index_type<stealth_nullifier_index>().indices().get<by_nullifier_image>();
   const auto& bbo_idx = d.get_index_type<blinded_balance_index>().indices().get<by_commitment>();

   share_type total_input_value = 0;
   for ( const auto& input : op.inputs )
   {
      // Verify the commitment exists in the blind balance index
      auto bbo_itr = bbo_idx.find( input.commitment );
      FC_ASSERT( bbo_itr != bbo_idx.end(),
                 "blind_to_key_transfer input commitment not found in blind balance index" );
      FC_ASSERT( !bbo_itr->spent,
                 "blind_to_key_transfer input commitment already spent" );
      FC_ASSERT( bbo_itr->asset_id == op.fee.asset_id,
                 "blind_to_key_transfer input asset mismatch" );

      // Check key images are not already nullified (double-spend protection)
      auto nullifier_itr = nullifier_idx.find( fc::sha256( reinterpret_cast<const char*>(input.key_image_v1.data()), input.key_image_v1.size() ) );
      FC_ASSERT( nullifier_itr == nullifier_idx.end(),
                 "blind_to_key_transfer input key_image_v1 already nullified (double-spend)" );
      auto nullifier_itr2 = nullifier_idx.find( fc::sha256( reinterpret_cast<const char*>(input.key_image_v2.data()), input.key_image_v2.size() ) );
      FC_ASSERT( nullifier_itr2 == nullifier_idx.end(),
                 "blind_to_key_transfer input key_image_v2 already nullified (double-spend)" );

      // TODO: Verify stealth_recovery_proof (Sigma proof of equal representation)
      // This requires calling stealth_evaluator verification functions.
      // Without this proof verification, the input authorization is not cryptographically
      // enforced. Full verification must be added before mainnet activation.
   }

   // Note: Conservation (sum of input values == amount + fee) is enforced by
   // the stealth recovery_proof verification. Without it, we cannot verify
   // that the input values sum to the expected amount. This is a limitation
   // of the initial implementation; full conservation verification requires
   // integration with stealth_evaluator::stealth_verify_recovery_proof.

   return {};
}

void_result blind_to_key_transfer_evaluator::do_apply(const blind_to_key_transfer_operation& op)
{
   database& d = db();

   // Credit TEMP_ACCOUNT with fee first; the evaluator framework debits it
   // after do_apply() via db_adjust_balance(fee_payer, -fee). Net zero on
   // TEMP_ACCOUNT. Fee is protocol-retained (paid to fee pool).
   d.adjust_balance( op.fee_payer(), op.fee );

   // Look up or create receiver key balance object
   auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto to_itr = kbo_idx.find( boost::make_tuple( op.to, op.fee.asset_id ) );

   if ( to_itr != kbo_idx.end() )
   {
      // Credit existing object
      d.modify( *to_itr, [&]( key_balance_object& kbo ) {
         kbo.balance.amount += op.amount;
         kbo.last_update = d.head_block_time();
         kbo.kdf_nonce += 1;
      } );
   }
   else
   {
      // Create new key_balance_object
      d.create<key_balance_object>( [&]( key_balance_object& kbo ) {
         kbo.owner_hash = op.to;
         kbo.balance = asset( op.amount, op.fee.asset_id );
         kbo.last_update = d.head_block_time();
         kbo.kdf_nonce = op.to_nonce + 1; // nonce was validated, increment for next use
      } );
   }

   // Mark inputs as spent and write nullifiers
   const auto& bbo_idx = d.get_index_type<blinded_balance_index>().indices().get<by_commitment>();
   const auto& nullifier_idx = d.get_index_type<stealth_nullifier_index>().indices().get<by_nullifier_image>();

   for ( const auto& input : op.inputs )
   {
      // Mark blinded_balance_object as spent
      auto bbo_itr = bbo_idx.find( input.commitment );
      if ( bbo_itr != bbo_idx.end() )
      {
         d.modify( *bbo_itr, [&]( blinded_balance_object& obj ) {
            obj.spent = true;
         } );
      }

      // Write nullifiers for both key images
      fc::sha256 nullifier_v1 = fc::sha256::hash( reinterpret_cast<const char*>(input.key_image_v1.data()), input.key_image_v1.size() );
      fc::sha256 nullifier_v2 = fc::sha256::hash( reinterpret_cast<const char*>(input.key_image_v2.data()), input.key_image_v2.size() );

      d.create<stealth_nullifier_object>( [&]( stealth_nullifier_object& obj ) {
         obj.key_image = nullifier_v1;
         obj.proof_version = 2; // V2
         obj.created = db().head_block_time();
      } );
      d.create<stealth_nullifier_object>( [&]( stealth_nullifier_object& obj ) {
         obj.key_image = nullifier_v2;
         obj.proof_version = 2; // V2
         obj.created = db().head_block_time();
      } );
   }

   // Fee is protocol-retained (burned)

   return {};
}

} } // graphene::chain
