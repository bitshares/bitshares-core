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

#include <graphene/chain/key_to_blind_transfer_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/stealth_evaluator.hpp>
#include <graphene/chain/stealth_proof.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/key_memo.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>

namespace graphene { namespace chain {

void_result key_to_blind_transfer_evaluator::do_evaluate(const key_to_blind_transfer_operation& op)
{
   database& d = db();

   // Fork 3 gate
   FC_ASSERT( d.head_block_time() >= HARDFORK_BTS_KA_1_TIME,
              "key_to_blind_transfer operations disabled before Fork 3 activation" );
   FC_ASSERT( d.get_global_properties().parameters.get_pq_key_addressing_active(),
              "pq_key_addressing_active latch must be set for key_to_blind_transfer" );

   // BSIP-141 gate: no new blind value enters lane C except through the ladder
   FC_ASSERT( d.get_global_properties().parameters.get_pq_serialization_active(),
              "pq_serialization_active must be set for key_to_blind_transfer" );
   FC_ASSERT( !d.is_stealth_active(),
              "key_to_blind_transfer is disabled while stealth_active is set" );
   stealth_check_blind_gate( d );
   stealth_check_asset_gate( d, op.amount.asset_id );

   // V1 sunset
   if( d.is_stealth_active() && d.head_block_time() >= stealth_v1_sunset_time( d ) )
      FC_ASSERT( false, "key_to_blind_transfer is frozen past V1 sunset" );

   // Pool depth floor (only when stealth is active; key_to_blind_transfer
   // deposits value INTO the blind pool, so it doesn't need pre-existing depth).
   if( d.is_stealth_active() )
      FC_ASSERT( stealth_pool_depth( d, op.amount.asset_id ) >= GRAPHENE_STEALTH_BLIND_POOL_FLOOR,
                 "Blind pool below floor: key_to_blind_transfer halted" );

   // F-01 verification-work budget: per-output range proof + conservation kernel
   uint32_t work = GRAPHENE_STEALTH_WORK_US_PER_KERNEL;           // conservation kernel
   work += (uint32_t)op.outputs.size() * GRAPHENE_STEALTH_WORK_US_PER_RANGE_PROOF; // per-output BP+
   stealth_check_blind_work_gate( d, work );

   // Validate sender key hash
   FC_ASSERT( !op.from.is_null(), "key_to_blind_transfer from key hash must not be null" );

   // Validate sender PQ key is ML-DSA-87
   FC_ASSERT( op.from_key.which() == 0,
              "key_to_blind_transfer from_key must be ML-DSA-87 (tag 0)" );

   // Validate that from_key hash matches from key hash
   const pq_key_hash_type expected_from_hash =
      pq_key_hash_raw( op.from_key.which(), op.from_key.data() );
   FC_ASSERT( op.from == expected_from_hash,
              "key_to_blind_transfer from key hash does not match from_key" );

   // Validate nonce and balance
   const auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto from_itr = kbo_idx.find( boost::make_tuple( op.from, op.amount.asset_id ) );
   FC_ASSERT( from_itr != kbo_idx.end(),
              "key_to_blind_transfer sender has no key_balance_object for asset ${a}",
              ("a", op.amount.asset_id) );
   FC_ASSERT( from_itr->kdf_nonce == op.from_nonce,
              "key_to_blind_transfer nonce mismatch: expected ${e}, got ${g}",
              ("e", from_itr->kdf_nonce)("g", op.from_nonce) );

   FC_ASSERT( from_itr->balance.amount >= op.amount.amount + op.fee.amount,
              "key_to_blind_transfer insufficient balance: have ${h}, need ${n}",
              ("h", from_itr->balance.amount)("n", op.amount.amount + op.fee.amount) );

   // Verify ML-DSA-87 signature over canonical message (ML-DSA hashes internally)
   // Canonical message: "BTS-PQ-K2B/v1" || from || amount || blinding_factor || fee.asset_id || fee.amount || from_nonce
   size_t msg_size = fc::raw::pack_size(std::string("BTS-PQ-K2B/v1")) +
                     fc::raw::pack_size(op.from) +
                     fc::raw::pack_size(op.amount) +
                     fc::raw::pack_size(op.blinding_factor) +
                     fc::raw::pack_size(op.fee.asset_id) +
                     fc::raw::pack_size(op.fee.amount) +
                     fc::raw::pack_size(op.from_nonce);
   std::vector<char> msg_buf(msg_size);
   fc::datastream<char*> ds(msg_buf.data(), msg_buf.size());
   fc::raw::pack(ds, std::string("BTS-PQ-K2B/v1"));
   fc::raw::pack(ds, op.from);
   fc::raw::pack(ds, op.amount);
   fc::raw::pack(ds, op.blinding_factor);
    fc::raw::pack(ds, op.fee.asset_id);
   fc::raw::pack(ds, op.fee.amount);
   fc::raw::pack(ds, op.from_nonce);

   fc::mldsa87_public_key pk( op.from_key.data() );
   FC_ASSERT( fc::mldsa87_verify( pk, msg_buf, op.signature ),
              "key_to_blind_transfer signature verification failed" );

   // ---- Deposit-side verification (E-B-1 remediation) ----
   // Without these checks, an attacker could submit outputs whose committed
   // values don't sum to op.amount (value creation out of thin air), or
   // outputs with invalid range proofs (negative or oversized committed
   // values). The sender side (balance, nonce, signature) is already
   // verified above; this closes the deposit side.

   // 1. Range proof verification for each blinded output.
   //    Tries V1 (Borromean) first, then V2 (Bulletproofs+). Both must fail
   //    to reject — fail-closed, no silent fallback.
   for ( const auto& out : op.outputs )
   {
      FC_ASSERT( !out.range_proof.empty(),
                 "key_to_blind_transfer output missing range proof" );
      std::vector<char> proof( out.range_proof.begin(), out.range_proof.end() );

      uint64_t min_v = 0, max_v = 0;
      if ( stealth_verify_range_v1( out.commitment, proof, min_v, max_v ) )
      {
         FC_ASSERT( min_v == 0,
                    "key_to_blind_transfer V1 range proof must claim min_value 0" );
      }
      else
      {
         std::string err;
         std::vector<fc::ecc::commitment_type> cs = { out.commitment };
         FC_ASSERT( stealth_verify_bp_plus( 1, proof, cs, err ),
                    "key_to_blind_transfer range proof does not verify "
                    "(V1 and V2 both failed): ${e}",
                    ("e", err) );
      }
   }

   // 2. Conservation kernel (Mimblewimble-style):
   //    C_in == sum(C_out_i) + 0*G
   //    C_in = blind(op.blinding_factor, amount)
   //    The fee is paid separately and is NOT part of the conservation kernel
   //    because it's debited through the normal fee path (db_adjust_balance).
   //    Expanding:
   //      blinding_factor*G + amount*H == sum(blind_i)*G + sum(amount_i)*H
   //      => blinding_factor == sum(blind_i) (mod n) && amount == sum(amount_i)
   {
      std::vector<fc::ecc::commitment_type> in_cs;
      in_cs.reserve( 1 );
      in_cs.push_back( fc::ecc::blind( op.blinding_factor,
                                        op.amount.amount.value ) );

      std::vector<fc::ecc::commitment_type> out_cs;
      out_cs.reserve( op.outputs.size() );
      for ( const auto& out : op.outputs )
         out_cs.push_back( out.commitment );

      FC_ASSERT( fc::ecc::verify_sum( in_cs, out_cs, 0 ),
                 "key_to_blind_transfer conservation mismatch: output values "
                 "do not sum to transferred amount" );
   }

   // FS-1A binding assert: key_memo recipient_kem must hash to op.from (sender)
   // for key_to_blind_transfer — the memo is encrypted to the sender's key hash
   // as a cover note; per-output memo on stealth_blind_output binds to outputs.
   if ( op.key_memo.valid() )
   {
      FC_ASSERT( key_memo_key_hash( op.key_memo->recipient_kem ) == op.from,
                 "key_to_blind_transfer key_memo recipient_kem must bind to from" );
   }

   return {};
}

void_result key_to_blind_transfer_evaluator::do_apply(const key_to_blind_transfer_operation& op)
{
   database& d = db();

   // Credit TEMP_ACCOUNT with fee first; the evaluator framework debits it
   // after do_apply() via db_adjust_balance(fee_payer, -fee). Net zero on
   // TEMP_ACCOUNT. The fee is actually paid from the sender's kbo below.
   d.adjust_balance( op.fee_payer(), op.fee );

   // Look up sender key balance object
   auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   auto from_itr = kbo_idx.find( boost::make_tuple( op.from, op.amount.asset_id ) );
   FC_ASSERT( from_itr != kbo_idx.end(),
              "key_to_blind_transfer sender key_balance_object not found" );

   // Debit sender: amount + fee, increment nonce
   d.modify( *from_itr, [&]( key_balance_object& kbo ) {
      kbo.balance.amount -= op.amount.amount + op.fee.amount;
      kbo.last_update = d.head_block_time();
      kbo.kdf_nonce += 1;
   } );

   // Update confidential supply
   const auto& add = op.amount.asset_id(db()).dynamic_asset_data_id(db());
   db().modify( add, [&]( asset_dynamic_data_object& obj ){
      obj.confidential_supply += op.amount.amount;
      FC_ASSERT( obj.confidential_supply >= 0 );
   });
   stealth_shadow_add( db(), op.amount.asset_id, op.amount.amount );

   // Create blinded_balance_object entries for each output
   const bool post_stealth = db().is_stealth_active();
   for ( const auto& out : op.outputs )
   {
      db().create<blinded_balance_object>( [&]( blinded_balance_object& obj ){
         obj.asset_id   = op.amount.asset_id;
         obj.owner      = out.owner;
         obj.commitment = out.commitment;
         if ( post_stealth )
         {
            obj.created_block = db().head_block_num() + 1;
            obj.created_time  = db().head_block_time();
         }
      } );
   }

   // Fee is protocol-retained (burned) - included in sender debit above

   return {};
}

} } // graphene::chain
