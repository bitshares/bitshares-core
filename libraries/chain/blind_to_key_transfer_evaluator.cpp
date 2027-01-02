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
#include <graphene/chain/stealth_evaluator.hpp>
#include <graphene/chain/stealth_proof.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/key_memo.hpp>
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

   // BSIP-141 gate: no new blind value enters lane C except through the ladder
   FC_ASSERT( d.get_global_properties().parameters.get_pq_serialization_active(),
              "pq_serialization_active must be set for blind_to_key_transfer" );
   FC_ASSERT( !d.is_stealth_active(),
              "blind_to_key_transfer is disabled while stealth_active is set" );
   stealth_check_blind_gate( d );
   stealth_check_asset_gate( d, op.fee.asset_id );

   // V1 sunset
   if( d.head_block_time() >= stealth_v1_sunset_time( d ) )
      FC_ASSERT( false, "blind_to_key_transfer is frozen past V1 sunset" );

   // Pool depth floor
   FC_ASSERT( stealth_pool_depth( d, op.fee.asset_id ) >= GRAPHENE_STEALTH_BLIND_POOL_FLOOR,
              "Blind pool below floor: blind_to_key_transfer halted" );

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

   // F-01 verification-work budget: per-input recovery proof + conservation kernel
   uint32_t work = GRAPHENE_STEALTH_WORK_US_PER_KERNEL;           // conservation kernel
   work += (uint32_t)op.inputs.size() * GRAPHENE_STEALTH_WORK_US_PER_KERNEL; // per-input recovery proof
   stealth_check_blind_work_gate( d, work );

   // Validate each stealth input
   const auto& nullifier_idx = d.get_index_type<stealth_nullifier_index>().indices().get<by_nullifier_image>();
   const auto& bbo_idx = d.get_index_type<blinded_balance_index>().indices().get<by_commitment>();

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
      FC_ASSERT( bbo_itr->owner == input.owner,
                 "blind_to_key_transfer input owner mismatch" );

      // Verify stealth_recovery_proof: binds both key images to the commitment's opening
      // (Sigma proof of equal representation — without it the opener is unconstrained)
      std::string rerr;
      FC_ASSERT( stealth_verify_recovery_proof( input.commitment, input.key_image_v1,
                 input.key_image_v2, input.recovery_proof.proof_bytes,
                 op.fee.asset_id.instance.value, rerr ),
                 "blind_to_key_transfer recovery proof does not verify: ${e}", ("e", rerr) );

      // Check key images are not already nullified (both version legs, absolute tagging)
      {
         const std::vector<char> i1( input.key_image_v1.begin(), input.key_image_v1.end() );
         const std::vector<char> i2( input.key_image_v2.begin(), input.key_image_v2.end() );
         FC_ASSERT( nullifier_idx.find( nullifier_key( i1 ) ) == nullifier_idx.end(),
                    "blind_to_key_transfer V1 key image already nullified (double-spend)" );
         FC_ASSERT( nullifier_idx.find( nullifier_key( i2 ) ) == nullifier_idx.end(),
                    "blind_to_key_transfer V2 key image already nullified (double-spend)" );
      }
   }

   // Duplicate commitment within one op would double-remove an index entry
   for( size_t a = 0; a < op.inputs.size(); ++a )
      for( size_t b = a + 1; b < op.inputs.size(); ++b )
         FC_ASSERT( op.inputs[a].commitment != op.inputs[b].commitment,
                    "Duplicate commitment within blind_to_key_transfer" );

   // Conservation kernel (Mimblewimble-style):
   //   sum(C_in) - blind(excess, amount + fee) == 0*G
   // i.e. sum(blind_i) == excess and sum(value_i) == amount + fee
   {
      std::vector<fc::ecc::commitment_type> in_cs;
      in_cs.reserve( op.inputs.size() );
      for( const auto& in : op.inputs )
         in_cs.push_back( in.commitment );

      std::vector<fc::ecc::commitment_type> out_cs;
      out_cs.push_back( fc::ecc::blind( op.excess,
                                        op.fee.amount.value + op.amount.value ) );

      FC_ASSERT( fc::ecc::verify_sum( in_cs, out_cs, 0 ),
                 "blind_to_key_transfer conservation mismatch" );
   }

   // FS-1A binding assert note: blind_to_key_transfer's to_key is ML-DSA-87
   // (pq_public_key_type), not a KEM key. Direct recipient_kem comparison is
   // not possible until bts1k full-key address form (WP-F3) provides a KEM
   // component on the address. Binding is deferred to WP-F3.

   return {};
}

void_result blind_to_key_transfer_evaluator::do_apply(const blind_to_key_transfer_operation& op)
{
   database& d = db();

   // Credit TEMP_ACCOUNT with fee first; framework debits it after do_apply()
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

   // Remove inputs and write nullifiers with correct version tags
   // key_image_v1 is the V1-domain image (tag V1), key_image_v2 is V2-domain (tag V2)
   const auto& bbo_idx = d.get_index_type<blinded_balance_index>().indices().get<by_commitment>();
   int32_t spent_counted = 0;

   for ( const auto& input : op.inputs )
   {
      // Remove blinded_balance_object (not just mark spent — spent flag is retired)
      auto bbo_itr = bbo_idx.find( input.commitment );
      if ( bbo_itr != bbo_idx.end() )
      {
         if ( bbo_itr->created_block != 0 ) ++spent_counted;
         d.remove( *bbo_itr );
      }

      // Write nullifiers: V1 domain for key_image_v1, V2 domain for key_image_v2
      const std::vector<char> i1( input.key_image_v1.begin(), input.key_image_v1.end() );
      const std::vector<char> i2( input.key_image_v2.begin(), input.key_image_v2.end() );

      d.create<stealth_nullifier_object>( [&]( stealth_nullifier_object& obj ) {
         obj.key_image = nullifier_key( i1 );
         obj.proof_version = GRAPHENE_STEALTH_PROOF_V1;
         obj.created = db().head_block_time();
      } );
      d.create<stealth_nullifier_object>( [&]( stealth_nullifier_object& obj ) {
         obj.key_image = nullifier_key( i2 );
         obj.proof_version = GRAPHENE_STEALTH_PROOF_V2;
         obj.created = db().head_block_time();
      } );
   }

   // Debit confidential_supply: amount + fee leave the blind pool
   const auto& add = op.fee.asset_id( d ).dynamic_asset_data_id( d );
   d.modify( add, [&]( asset_dynamic_data_object& obj ) {
      obj.confidential_supply -= ( op.amount.value + op.fee.amount.value );
      FC_ASSERT( obj.confidential_supply >= 0 );
   } );
   stealth_shadow_add( d, op.fee.asset_id, share_type( -( op.amount.value + op.fee.amount.value ) ) );

   // Pool counter: metadata-bearing inputs removed (no outputs created)
   stealth_pool_count_add( d, op.fee.asset_id, -spent_counted );

   // Transparent exit (zero outputs) — no parity subsidy
   stealth_consume_parity_subsidy( d, !trx_state->skip_fee_schedule_check,
                                   op.fee.asset_id, 0,
                                   calculate_fee_for_operation( operation( op ) ),
                                   core_fee_paid, 0 );

   // Blind op counting
   stealth_count_blind_op( d );
   // Recompute work for the counter (same formula as do_evaluate)
   uint32_t apply_work = GRAPHENE_STEALTH_WORK_US_PER_KERNEL;
   apply_work += (uint32_t)op.inputs.size() * GRAPHENE_STEALTH_WORK_US_PER_KERNEL;
   stealth_count_blind_work( d, apply_work );

   return {};
}

} } // graphene::chain
