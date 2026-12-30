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

#include <graphene/chain/key_account_create_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/exception/exception.hpp>

#include <set>
#include <vector>

namespace graphene { namespace chain {

void_result key_account_create_evaluator::do_evaluate(const key_account_create_operation& op)
{
   database& d = db();

   // Fork 3 gate: reject before activation or when latch is not set
   FC_ASSERT( d.head_block_time() >= HARDFORK_BTS_KA_1_TIME,
              "key_account_create operations disabled before Fork 3 activation" );
   FC_ASSERT( d.get_global_properties().parameters.get_pq_key_addressing_active(),
              "pq_key_addressing_active latch must be set for key_account_create" );

   // Name must be valid
   FC_ASSERT( is_valid_name( op.name ), "key_account_create name '${n}' is not valid", ("n", op.name) );

   // Account name must not already exist
   auto& acnt_idx = d.get_index_type<account_index>().indices().get<by_name>();
   FC_ASSERT( acnt_idx.find( op.name ) == acnt_idx.end(),
              "Account '${a}' already exists.", ("a", op.name) );

   // Fee tier: basic for cheap names, premium otherwise (§4.5: is_cheap_name
   // selects basic vs premium, including account_fee_scale_bitshifts scaling)
   const auto& current_fees = d.current_fee_schedule();
   const auto& kac_params = current_fees.get<key_account_create_operation>();
   share_type required_fee = is_cheap_name( op.name )
                                 ? kac_params.basic_fee
                                 : kac_params.premium_fee;

   // Apply account_fee_scale_bitshifts scaling (mirrors account_evaluator.cpp):
   // basic_fee <<= account_fee_scale_bitshifts  (share_type is fc::safe<long>,
   // which lacks operator<<=, so shift via raw uint64 arithmetic)
   const auto& global_properties = d.get_global_properties();
   if ( global_properties.parameters.account_fee_scale_bitshifts != 0 )
      required_fee = share_type( uint64_t( required_fee.value )
                                 << global_properties.parameters.account_fee_scale_bitshifts );

   // Add per-kbyte data fee
   auto size = fc::raw::pack_size( op );
   required_fee += (share_type)( (size / 1024 + (size % 1024 ? 1 : 0)) * kac_params.price_per_kbyte );

   FC_ASSERT( op.fee.amount >= required_fee,
              "Insufficient fee for key_account_create: paid ${p}, required ${r}",
              ("p", op.fee.amount)("r", required_fee) );

   // When fee_paying_account is unset, the swept core balance must cover the fee.
   // Also zero out fee_from_account and core_fee_paid to prevent the framework from
   // debiting the fee_payer (committee account) via db_adjust_balance in apply().
   // The fee is instead paid from swept balance in do_apply() instead.
   if ( !op.fee_paying_account.valid() )
   {
      const pq_key_hash_type key_hash = pq_key_hash_raw( op.key.which(), op.key.data() );
      auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
      share_type swept_core = 0;
      auto lower = kbo_idx.lower_bound( boost::make_tuple( key_hash, asset_id_type() ) );
      for ( auto itr = lower; itr != kbo_idx.end() && itr->owner_hash == key_hash; ++itr )
      {
         if ( itr->balance.asset_id == asset_id_type() )
            swept_core += itr->balance.amount;
      }
      FC_ASSERT( swept_core >= required_fee,
                 "Swept core balance insufficient for key_account_create fee: swept ${s}, required ${r}",
                 ("s", swept_core)("r", required_fee) );

      // Prevent framework from debiting fee_payer (committee) when no fee_paying_account.
      // The fee is paid from swept core balance in do_apply() instead.
      fee_from_account = asset(0);
      core_fee_paid = 0;
   }

   return {};
}

object_id_type key_account_create_evaluator::do_apply(const key_account_create_operation& op)
{
   database& d = db();

   // Compute the PQ key hash for sweeping
   const pq_key_hash_type key_hash = pq_key_hash_raw( op.key.which(), op.key.data() );

   // Determine registrar/referrer and fee payment mode
   const bool has_fee_payer = op.fee_paying_account.valid();
   const account_id_type registrar = has_fee_payer ? *op.fee_paying_account : GRAPHENE_NULL_ACCOUNT;
   const account_id_type referrer  = has_fee_payer ? *op.fee_paying_account : GRAPHENE_NULL_ACCOUNT;
   const account_id_type lifetime  = has_fee_payer ? *op.fee_paying_account : GRAPHENE_NULL_ACCOUNT;

   // Create the new account object
   const auto& new_acnt_object = d.create<account_object>( [&]( account_object& obj ) {
      obj.registrar = registrar;
      obj.referrer = referrer;
      obj.lifetime_referrer = lifetime;

      const auto& global_properties = d.get_global_properties();
      if ( has_fee_payer )
      {
         obj.network_fee_percentage = global_properties.parameters.network_percent_of_fee;
         obj.lifetime_referrer_fee_percentage = global_properties.parameters.lifetime_referrer_percent_of_fee;
      }
      else
      {
         // No fee_paying_account: referral economy disabled for this account
         obj.network_fee_percentage = 0;
         obj.lifetime_referrer_fee_percentage = 0;
      }
      obj.referrer_rewards_percentage = 0;

      obj.name = op.name;

      // Bind owner and active authority to the PQ key
      authority owner_auth;
      owner_auth.weight_threshold = 1;
      owner_auth.pq_key_auths.value[ op.key ] = 1;
      obj.owner = owner_auth;

      authority active_auth;
      active_auth.weight_threshold = 1;
      active_auth.pq_key_auths.value[ op.key ] = 1;
      obj.active = active_auth;

      obj.statistics = d.create<account_statistics_object>( [&]( account_statistics_object& s ) {
         s.owner = obj.id;
         s.name = obj.name;
         s.is_voting = false;
      } ).id;

      obj.creation_block_num = d._current_block_num;
      obj.creation_time = d.head_block_time();
   } );

   // Sweep all key balances for this PQ key into the new account
   auto& kbo_idx = d.get_index_type<key_balance_index>().indices().get<by_owner>();
   const auto& kbo_idx_const = kbo_idx; // const view for iteration

   // Collect all matching balance IDs first (index is modified during iteration)
   std::vector<key_balance_id_type> balances_to_sweep;
   auto lower = kbo_idx_const.lower_bound( boost::make_tuple( key_hash, asset_id_type() ) );
   for ( auto itr = lower; itr != kbo_idx_const.end() && itr->owner_hash == key_hash; ++itr )
   {
      balances_to_sweep.push_back( key_balance_id_type( itr->id ) );
   }

   const account_id_type new_acct_id = account_id_type( new_acnt_object.id );
   share_type swept_core_balance = 0;

   for ( const auto& bid : balances_to_sweep )
   {
      const key_balance_object& kbo = bid(d);
      FC_ASSERT( kbo.owner_hash == key_hash,
                 "key_account_create balance owner hash mismatch: balance ${id} is owned by a different PQ key",
                 ("id", bid) );

      // Track swept core balance for fee payment when no fee_paying_account
      if ( kbo.balance.asset_id == asset_id_type() )
         swept_core_balance += kbo.balance.amount;

      // Credit the new account with the full balance
      d.adjust_balance( new_acct_id, kbo.balance );

      // Remove the key_balance_object (full-claim semantics)
      d.remove( kbo );
   }

   // Pay fee from swept core balance if no fee_paying_account
   if ( !has_fee_payer )
   {
      FC_ASSERT( swept_core_balance >= op.fee.amount,
                 "Swept core balance insufficient for key_account_create fee: swept ${s}, required ${r}",
                 ("s", swept_core_balance)("r", op.fee.amount) );

      // Debit the fee from the new account's core balance (swept balance pays)
      d.adjust_balance( new_acct_id, -op.fee );
   }

   return new_acnt_object.id;
}

} } // graphene::chain
