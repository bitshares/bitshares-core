/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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

#include <fc/uint128.hpp>

#include <graphene/protocol/market.hpp>
#include <graphene/protocol/anchor.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/anchor_object.hpp>
#include <graphene/chain/cse_encoding.hpp>
#include <graphene/chain/cse_field_table.hpp>
#include <graphene/chain/fba_accumulator_id.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/pruning_policy.hpp>
#include <graphene/chain/state_mmr.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/balance_object.hpp>
#include <graphene/chain/budget_record_object.hpp>
#include <graphene/chain/buyback_object.hpp>
#include <graphene/chain/chain_property_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/fba_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/htlc_object.hpp>
#include <graphene/chain/market_object.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/special_authority_object.hpp>
#include <graphene/chain/ticket_object.hpp>
#include <graphene/chain/vesting_balance_object.hpp>
#include <graphene/chain/vote_count.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/worker_object.hpp>
#include <graphene/chain/custom_authority_object.hpp>
#include <graphene/chain/liquidity_pool_object.hpp>
#include <graphene/chain/samet_fund_object.hpp>
#include <graphene/chain/credit_offer_object.hpp>
#include <graphene/chain/block_summary_object.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/witness_schedule_object.hpp>
#include <graphene/chain/withdraw_permission_object.hpp>

#include <algorithm>
#include <graphene/chain/stealth_evaluator.hpp>

namespace graphene { namespace chain {

template<class Index>
vector<std::reference_wrapper<const typename Index::object_type>> database::sort_votable_objects(size_t count) const
{
   using ObjectType = typename Index::object_type;
   const auto& all_objects = get_index_type<Index>().indices();
   count = std::min(count, all_objects.size());
   vector<std::reference_wrapper<const ObjectType>> refs;
   if( count == 0 )
      return refs;
   refs.reserve(all_objects.size());
   std::transform(all_objects.begin(), all_objects.end(),
                  std::back_inserter(refs),
                  [](const ObjectType& o) { return std::cref(o); });
   if( refs.empty() )
      return refs;
   std::partial_sort(refs.begin(), refs.begin() + count, refs.end(),
                   [this](const ObjectType& a, const ObjectType& b)->bool {
      share_type oa_vote = _vote_tally_buffer[a.vote_id];
      share_type ob_vote = _vote_tally_buffer[b.vote_id];
      if( oa_vote != ob_vote )
         return oa_vote > ob_vote;
      return a.vote_id < b.vote_id;
   });

   refs.resize(count, refs.front());
   return refs;
}

template<class Type>
void database::perform_account_maintenance(Type tally_helper)
{
   const auto& bal_idx = get_index_type< account_balance_index >().indices().get< by_maintenance_flag >();
   if( bal_idx.begin() != bal_idx.end() )
   {
      auto bal_itr = bal_idx.rbegin();
      while( bal_itr->maintenance_flag )
      {
         const account_balance_object& bal_obj = *bal_itr;

         modify( get_account_stats_by_owner( bal_obj.owner ), [&bal_obj](account_statistics_object& aso) {
            aso.core_in_balance = bal_obj.balance;
         });

         modify( bal_obj, []( account_balance_object& abo ) {
            abo.maintenance_flag = false;
         });

         bal_itr = bal_idx.rbegin();
      }
   }

   const auto& stats_idx = get_index_type< account_stats_index >().indices().get< by_maintenance_seq >();
   auto stats_itr = stats_idx.lower_bound( true );

   while( stats_itr != stats_idx.end() )
   {
      const account_statistics_object& acc_stat = *stats_itr;
      const account_object& acc_obj = acc_stat.owner( *this );
      ++stats_itr;

      if( acc_stat.has_some_core_voting() )
         tally_helper( acc_obj, acc_stat );

      if( acc_stat.has_pending_fees() )
         acc_stat.process_fees( acc_obj, *this );
   }

}

/// @brief A visitor for @ref worker_type which calls pay_worker on the worker within
struct worker_pay_visitor
{
   private:
      share_type pay;
      database& db;

   public:
      worker_pay_visitor(share_type pay, database& db)
         : pay(pay), db(db) {}

      typedef void result_type;
      template<typename W>
      void operator()(W& worker)const
      {
         worker.pay_worker(pay, db);
      }
};

void database::update_worker_votes()
{
   const auto& idx = get_index_type<worker_index>().indices().get<by_account>();
   auto itr = idx.begin();
   auto itr_end = idx.end();
   bool allow_negative_votes = (head_block_time() < HARDFORK_607_TIME);
   while( itr != itr_end )
   {
      modify( *itr, [this,allow_negative_votes]( worker_object& obj )
      {
         obj.total_votes_for = _vote_tally_buffer[obj.vote_for];
         obj.total_votes_against = allow_negative_votes ? _vote_tally_buffer[obj.vote_against] : 0;
      });
      ++itr;
   }
}

void database::pay_workers( share_type& budget )
{
   const auto head_time = head_block_time();
//   ilog("Processing payroll! Available budget is ${b}", ("b", budget));
   vector<std::reference_wrapper<const worker_object>> active_workers;
   // TODO optimization: add by_expiration index to avoid iterating through all objects
   get_index_type<worker_index>().inspect_all_objects([head_time, &active_workers](const object& o) {
      const worker_object& w = static_cast<const worker_object&>(o);
      if( w.is_active(head_time) && w.approving_stake() > 0 )
         active_workers.emplace_back(w);
   });

   // worker with more votes is preferred
   // if two workers exactly tie for votes, worker with lower ID is preferred
   std::sort(active_workers.begin(), active_workers.end(), [](const worker_object& wa, const worker_object& wb) {
      share_type wa_vote = wa.approving_stake();
      share_type wb_vote = wb.approving_stake();
      if( wa_vote != wb_vote )
         return wa_vote > wb_vote;
      return wa.id < wb.id;
   });

   const auto last_budget_time = get_dynamic_global_properties().last_budget_time;
   const auto passed_time_ms = head_time - last_budget_time;
   const auto passed_time_count = passed_time_ms.count();
   const auto day_count = fc::days(1).count();
   for( uint32_t i = 0; i < active_workers.size() && budget > 0; ++i )
   {
      const worker_object& active_worker = active_workers[i];
      share_type requested_pay = active_worker.daily_pay;

      // Note: if there is a good chance that passed_time_count == day_count,
      //       for better performance, can avoid the 128 bit calculation by adding a check.
      //       Since it's not the case on BitShares mainnet, we're not using a check here.
      fc::uint128_t pay = requested_pay.value;
      pay *= passed_time_count;
      pay /= day_count;
      requested_pay = static_cast<uint64_t>(pay);

      share_type actual_pay = std::min(budget, requested_pay);
      //ilog(" ==> Paying ${a} to worker ${w}", ("w", active_worker.id)("a", actual_pay));
      modify(active_worker, [&](worker_object& w) {
         w.worker.visit(worker_pay_visitor(actual_pay, *this));
      });

      budget -= actual_pay;
   }
}

void database::update_active_witnesses()
{ try {
   assert( !_witness_count_histogram_buffer.empty() );
   constexpr size_t two = 2;
   constexpr auto vid_witness = static_cast<size_t>( vote_id_type::witness ); // 1
   share_type stake_target = (_total_voting_stake[vid_witness]-_witness_count_histogram_buffer[0]) / two;

   /// accounts that vote for 0 or 1 witness do not get to express an opinion on
   /// the number of witnesses to have (they abstain and are non-voting accounts)

   share_type stake_tally = 0;

   size_t witness_count = 0;
   if( stake_target > 0 )
   {
      while( (witness_count < _witness_count_histogram_buffer.size() - 1)
             && (stake_tally <= stake_target) )
      {
         stake_tally += _witness_count_histogram_buffer[++witness_count];
      }
   }

   const chain_property_object& cpo = get_chain_properties();
   const global_property_object& gpo = get_global_properties();
   const bool pq_active = is_pq_serialization_active();

   witness_count = std::max( ( witness_count * two ) + 1,
                             (size_t)cpo.immutable_parameters.min_witness_count );

   // BTS-PQ-1 migration ladder (spec 4.11, F5). Effective witness deadline is
   // the explicit pq_witness_deadline when set, otherwise the recorded
   // pq_activation_time plus 182 days. The compile-time hardfork constant is
   // not a deadline anchor.
   uint32_t witness_deadline = gpo.parameters.get_pq_witness_deadline();
   if( witness_deadline == 0 && pq_active && gpo.pq_activation_time != 0 )
      witness_deadline = gpo.pq_activation_time + 182u * 86400u;
   const uint32_t head_time = head_block_time().sec_since_epoch();
   const bool pq_deadline_passed = witness_deadline != 0 && head_time >= witness_deadline;

   std::vector<std::reference_wrapper<const witness_object>> wits;
   if( pq_deadline_passed )
   {
      // At and after the deadline only PQ-keyed witnesses are eligible. The
      // schedule stays short when fewer than witness_count or min_witness_count
      // eligible witnesses exist; classical witnesses are never re-admitted.
      const auto& all_wits = get_index_type<witness_index>().indices();
      wits.reserve(all_wits.size());
      for( const witness_object& w : all_wits )
      {
         if( w.pq_signing_key.valid() )
            wits.emplace_back( w );
      }
      const size_t take = std::min<size_t>( witness_count, wits.size() );
      if( take > 0 )
      {
         std::partial_sort( wits.begin(), wits.begin() + take, wits.end(),
            [this]( const witness_object& a, const witness_object& b )->bool {
               share_type oa_vote = _vote_tally_buffer[a.vote_id];
               share_type ob_vote = _vote_tally_buffer[b.vote_id];
               if( oa_vote != ob_vote )
                  return oa_vote > ob_vote;
               return a.vote_id < b.vote_id;
            } );
      }
      wits.erase( wits.begin() + take, wits.end() );
   }
   else
   {
      // Before the deadline normal vote ordering applies; PQ keys grant no
      // sort preference.
      wits = sort_votable_objects<witness_index>( witness_count );
      if( wits.size() < cpo.immutable_parameters.min_witness_count )
         wits = sort_votable_objects<witness_index>(
             cpo.immutable_parameters.min_witness_count );
   }

   auto update_witness_total_votes = [this]( const witness_object& wit ) {
      modify( wit, [this]( witness_object& obj )
      {
         obj.total_votes = _vote_tally_buffer[obj.vote_id];
      });
   };

   if( _track_standby_votes )
   {
      const auto& all_witnesses = get_index_type<witness_index>().indices();
      for( const witness_object& wit : all_witnesses )
      {
         update_witness_total_votes( wit );
      }
   }
   else
   {
      for( const witness_object& wit : wits )
      {
         update_witness_total_votes( wit );
      }
   }

   // Update witness authority
   modify( get(GRAPHENE_WITNESS_ACCOUNT), [this,&wits]( account_object& a )
   {
      if( head_block_time() < HARDFORK_533_TIME )
      {
         uint64_t total_votes = 0;
         map<account_id_type, uint64_t> weights;
         a.active.set_weight_threshold(0);
         a.active.clear();

         for( const witness_object& wit : wits )
         {
            weights.emplace(wit.witness_account, _vote_tally_buffer[wit.vote_id]);
            total_votes += _vote_tally_buffer[wit.vote_id];
         }

         // total_votes is 64 bits. Subtract the number of leading low bits from 64 to get the number of useful bits,
         // then I want to keep the most significant 16 bits of what's left.
         // find_msb(0) is UB: on x86 it returns UINT_MAX, whose shift count is
         // masked to 48 by the CPU. Use 63 to reproduce bits_to_drop == 48
         // deterministically and preserve historical consensus weights.
         uint64_t votes_msb = total_votes ? boost::multiprecision::detail::find_msb(total_votes) : 63;
         constexpr uint8_t bits_to_keep_minus_one = 15;
         uint64_t bits_to_drop = (votes_msb > bits_to_keep_minus_one) ? (votes_msb - bits_to_keep_minus_one) : 0;
         for( const auto& weight : weights )
         {
            // Ensure that everyone has at least one vote. Zero weights aren't allowed.
            uint16_t votes = std::max((uint16_t)(weight.second >> bits_to_drop), uint16_t(1) );
            a.active.account_auths[weight.first] += votes;
            a.active.set_weight_threshold(a.active.weight_threshold + votes);
         }

         a.active.set_weight_threshold(a.active.weight_threshold / two);
         a.active.set_weight_threshold(a.active.weight_threshold + 1);
      }
      else
      {
         vote_counter vc;
         for( const witness_object& wit : wits )
            vc.add( wit.witness_account, _vote_tally_buffer[wit.vote_id] );
         vc.finish( a.active );
      }
   } );

   modify( gpo, [&wits]( global_property_object& gp )
   {
      gp.active_witnesses.clear();
      gp.active_witnesses.reserve(wits.size());
      std::transform(wits.begin(), wits.end(),
                     std::inserter(gp.active_witnesses, gp.active_witnesses.end()),
                     [](const witness_object& w) {
         return w.get_id();
      });
   });

} FC_CAPTURE_AND_RETHROW() } // GCOVR_EXCL_LINE

void database::update_active_committee_members()
{ try {
   assert( !_committee_count_histogram_buffer.empty() );
   constexpr size_t two = 2;
   constexpr auto vid_committee = static_cast<size_t>( vote_id_type::committee ); // 0
   share_type stake_target = (_total_voting_stake[vid_committee]-_committee_count_histogram_buffer[0]) / two;

   /// accounts that vote for 0 or 1 committee member do not get to express an opinion on
   /// the number of committee members to have (they abstain and are non-voting accounts)
   share_type stake_tally = 0;
   size_t committee_member_count = 0;
   if( stake_target > 0 )
   {
      while( (committee_member_count < _committee_count_histogram_buffer.size() - 1)
             && (stake_tally <= stake_target.value) )
      {
         stake_tally += _committee_count_histogram_buffer[++committee_member_count];
      }
   }

   const chain_property_object& cpo = get_chain_properties();

   committee_member_count = std::max( ( committee_member_count * two ) + 1,
                                      (size_t)cpo.immutable_parameters.min_committee_member_count );
   auto committee_members = sort_votable_objects<committee_member_index>( committee_member_count );

   auto update_committee_member_total_votes = [this]( const committee_member_object& cm ) {
      modify( cm, [this]( committee_member_object& obj )
      {
         obj.total_votes = _vote_tally_buffer[obj.vote_id];
      });
   };

   if( _track_standby_votes )
   {
      const auto& all_committee_members = get_index_type<committee_member_index>().indices();
      for( const committee_member_object& cm : all_committee_members )
      {
         update_committee_member_total_votes( cm );
      }
   }
   else
   {
      for( const committee_member_object& cm : committee_members )
      {
         update_committee_member_total_votes( cm );
      }
   }

   // Update committee authorities
   if( !committee_members.empty() )
   {
      const account_object& committee_account = get(GRAPHENE_COMMITTEE_ACCOUNT);
      modify( committee_account, [this,&committee_members](account_object& a)
      {
         if( head_block_time() < HARDFORK_533_TIME )
         {
            uint64_t total_votes = 0;
            map<account_id_type, uint64_t> weights;
            a.active.set_weight_threshold(0);
            a.active.clear();

            for( const committee_member_object& cm : committee_members )
            {
               weights.emplace( cm.committee_member_account, _vote_tally_buffer[cm.vote_id] );
               total_votes += _vote_tally_buffer[cm.vote_id];
            }

            // total_votes is 64 bits.
            // Subtract the number of leading low bits from 64 to get the number of useful bits,
            // then I want to keep the most significant 16 bits of what's left.
            // find_msb(0) is UB: on x86 it returns UINT_MAX, whose shift count is
            // masked to 48 by the CPU. Use 63 to reproduce bits_to_drop == 48
            // deterministically and preserve historical consensus weights.
            uint64_t votes_msb = total_votes ? boost::multiprecision::detail::find_msb(total_votes) : 63;
            constexpr uint8_t bits_to_keep_minus_one = 15;
            uint64_t bits_to_drop = (votes_msb > bits_to_keep_minus_one) ? (votes_msb - bits_to_keep_minus_one) : 0;
            for( const auto& weight : weights )
            {
               // Ensure that everyone has at least one vote. Zero weights aren't allowed.
               uint16_t votes = std::max((uint16_t)(weight.second >> bits_to_drop), uint16_t(1) );
               a.active.account_auths[weight.first] += votes;
               a.active.set_weight_threshold(a.active.weight_threshold + votes);
            }

            a.active.set_weight_threshold(a.active.weight_threshold / two);
            a.active.set_weight_threshold(a.active.weight_threshold + 1);
         }
         else
         {
            vote_counter vc;
            for( const committee_member_object& cm : committee_members )
               vc.add( cm.committee_member_account, _vote_tally_buffer[cm.vote_id] );
            vc.finish( a.active );
         }
      });
      modify( get(GRAPHENE_RELAXED_COMMITTEE_ACCOUNT), [&committee_account](account_object& a)
      {
         a.active = committee_account.active;
      });
   }
   modify( get_global_properties(), [&committee_members](global_property_object& gp)
   {
      gp.active_committee_members.clear();
      std::transform(committee_members.begin(), committee_members.end(),
                     std::inserter(gp.active_committee_members, gp.active_committee_members.begin()),
                     [](const committee_member_object& d) { return d.get_id(); });
   });
} FC_CAPTURE_AND_RETHROW() } // GCOVR_EXCL_LINE

void database::initialize_budget_record( fc::time_point_sec now, budget_record& rec )const
{
   const dynamic_global_property_object& dpo = get_dynamic_global_properties();
   const asset_object& core = get_core_asset();
   const asset_dynamic_data_object& core_dd = get_core_dynamic_data();

   rec.from_initial_reserve = core.reserved(*this);
   rec.from_accumulated_fees = core_dd.accumulated_fees;
   rec.from_unused_witness_budget = dpo.witness_budget;
   rec.max_supply = core.options.max_supply;

   if(    (dpo.last_budget_time == fc::time_point_sec())
       || (now <= dpo.last_budget_time) )
   {
      rec.time_since_last_budget = 0;
      return;
   }

   int64_t dt = (now - dpo.last_budget_time).to_seconds();
   rec.time_since_last_budget = uint64_t( dt );

   // We'll consider accumulated_fees to be reserved at the BEGINNING
   // of the maintenance interval.  However, for speed we only
   // call modify() on the asset_dynamic_data_object once at the
   // end of the maintenance interval.  Thus the accumulated_fees
   // are available for the budget at this point, but not included
   // in core.reserved().
   share_type reserve = rec.from_initial_reserve + core_dd.accumulated_fees;
   // Similarly, we consider leftover witness_budget to be burned
   // at the BEGINNING of the maintenance interval.
   reserve += dpo.witness_budget;

   fc::uint128_t budget_u128 = reserve.value;
   budget_u128 *= uint64_t(dt);
   budget_u128 *= GRAPHENE_CORE_ASSET_CYCLE_RATE;
   //round up to the nearest satoshi -- this is necessary to ensure
   //   there isn't an "untouchable" reserve, and we will eventually
   //   be able to use the entire reserve
   budget_u128 += ((uint64_t(1) << GRAPHENE_CORE_ASSET_CYCLE_RATE_BITS) - 1);
   budget_u128 >>= GRAPHENE_CORE_ASSET_CYCLE_RATE_BITS;
   if( budget_u128 < static_cast<fc::uint128_t>(reserve.value) )
      rec.total_budget = share_type(static_cast<uint64_t>(budget_u128));
   else
      rec.total_budget = reserve;

   return;
}

/**
 * Update the budget for witnesses and workers.
 */
void database::process_budget()
{
   try
   {
      const global_property_object& gpo = get_global_properties();
      const dynamic_global_property_object& dpo = get_dynamic_global_properties();
      const asset_dynamic_data_object& core = get_core_dynamic_data();
      fc::time_point_sec now = head_block_time();

      int64_t time_to_maint = (dpo.next_maintenance_time - now).to_seconds();
      //
      // The code that generates the next maintenance time should
      //    only produce a result in the future.  If this assert
      //    fails, then the next maintenance time algorithm is buggy.
      //
      assert( time_to_maint > 0 );
      //
      // Code for setting chain parameters should validate
      //    block_interval > 0 (as well as the humans proposing /
      //    voting on changes to block interval).
      //
      assert( gpo.parameters.block_interval > 0 );
      uint64_t blocks_to_maint = ( ( uint64_t(time_to_maint) + gpo.parameters.block_interval ) - 1 )
                                 / gpo.parameters.block_interval;

      // blocks_to_maint > 0 because time_to_maint > 0,
      // which means numerator is at least equal to block_interval

      budget_record rec;
      initialize_budget_record( now, rec );
      share_type available_funds = rec.total_budget;

      share_type witness_budget = gpo.parameters.witness_pay_per_block.value * blocks_to_maint;
      rec.requested_witness_budget = witness_budget;
      witness_budget = std::min(witness_budget, available_funds);
      rec.witness_budget = witness_budget;
      available_funds -= witness_budget;

      fc::uint128_t worker_budget_u128 = gpo.parameters.worker_budget_per_day.value;
      worker_budget_u128 *= uint64_t(time_to_maint);
      constexpr uint64_t seconds_per_day = 86400;
      worker_budget_u128 /= seconds_per_day;

      share_type worker_budget;
      if( worker_budget_u128 >= static_cast<fc::uint128_t>(available_funds.value) )
         worker_budget = available_funds;
      else
         worker_budget = static_cast<uint64_t>(worker_budget_u128);
      rec.worker_budget = worker_budget;
      available_funds -= worker_budget;

      share_type leftover_worker_funds = worker_budget;
      pay_workers(leftover_worker_funds);
      rec.leftover_worker_funds = leftover_worker_funds;
      available_funds += leftover_worker_funds;

      rec.supply_delta = ((( rec.witness_budget
         + rec.worker_budget )
         - rec.leftover_worker_funds )
         - rec.from_accumulated_fees )
         - rec.from_unused_witness_budget;

      modify(core, [&rec
#ifndef NDEBUG
                    ,&witness_budget,&worker_budget,&leftover_worker_funds,&dpo
#endif
                   ] ( asset_dynamic_data_object& _core )
      {
         _core.current_supply = (_core.current_supply + rec.supply_delta );

         assert( rec.supply_delta ==
                                   witness_budget
                                 + worker_budget
                                 - leftover_worker_funds
                                 - _core.accumulated_fees
                                 - dpo.witness_budget
                                );
         _core.accumulated_fees = 0;
      });

      modify(dpo, [&witness_budget, &now]( dynamic_global_property_object& _dpo )
      {
         // Since initial witness_budget was rolled into
         // available_funds, we replace it with witness_budget
         // instead of adding it.
         _dpo.witness_budget = witness_budget;
         _dpo.last_budget_time = now;
      });

      rec.current_supply = core.current_supply;
      create< budget_record_object >( [this,&rec]( budget_record_object& _rec )
      {
         _rec.time = head_block_time();
         _rec.record = rec;
      });

      // available_funds is money we could spend, but don't want to.
      // we simply let it evaporate back into the reserve.
   }
   FC_CAPTURE_AND_RETHROW() // GCOVR_EXCL_LINE
}

template< typename Visitor >
void visit_special_authorities( const database& db, Visitor visit )
{
   const auto& sa_idx = db.get_index_type< special_authority_index >().indices().get<by_id>();

   for( const special_authority_object& sao : sa_idx )
   {
      const account_object& acct = sao.account(db);
      if( !acct.owner_special_authority.is_type< no_special_authority >() )
      {
         visit( acct, true, acct.owner_special_authority );
      }
      if( !acct.active_special_authority.is_type< no_special_authority >() )
      {
         visit( acct, false, acct.active_special_authority );
      }
   }
}

void update_top_n_authorities( database& db )
{
   visit_special_authorities( db, [&db]( const account_object& acct, bool is_owner, const special_authority& auth )
   {
      if( auth.is_type< top_holders_special_authority >() )
      {
         // use index to grab the top N holders of the asset and vote_counter to obtain the weights

         const top_holders_special_authority& tha = auth.get< top_holders_special_authority >();
         vote_counter vc;
         const auto& bal_idx = db.get_index_type< account_balance_index >().indices().get< by_asset_balance >();
         uint8_t num_needed = tha.num_top_holders;
         if( 0 == num_needed )
            return;

         // find accounts
         const auto range = bal_idx.equal_range( boost::make_tuple( tha.asset ) );
         for( const account_balance_object& bal : boost::make_iterator_range( range.first, range.second ) )
         {
             assert( bal.asset_type == tha.asset );
             if( bal.owner == acct.id )
                continue;
             vc.add( bal.owner, bal.balance.value );
             --num_needed;
             if( 0 == num_needed )
                break;
         }

         db.modify( acct, [&vc,&is_owner]( account_object& a )
         {
            vc.finish( is_owner ? a.owner : a.active );
            if( !vc.is_empty() )
               a.top_n_control_flags |= (is_owner ? account_object::top_n_control_owner
                                                  : account_object::top_n_control_active);
         } );
      }
   } );
}

void split_fba_balance(
   database& db,
   uint64_t fba_id,
   uint16_t network_pct,
   uint16_t designated_asset_buyback_pct,
   uint16_t designated_asset_issuer_pct
)
{
   FC_ASSERT( ( uint32_t(network_pct) + designated_asset_buyback_pct ) + designated_asset_issuer_pct
              == GRAPHENE_100_PERCENT );
   const fba_accumulator_object& fba = fba_accumulator_id_type( fba_id )(db);
   if( 0 == fba.accumulated_fba_fees )
      return;

   const asset_dynamic_data_object& core_dd = db.get_core_dynamic_data();

   if( !fba.is_configured(db) )
   {
      ilog( "${n} core given to network at block ${b} due to non-configured FBA",
            ("n", fba.accumulated_fba_fees)("b", db.head_block_time()) );
      db.modify( core_dd, [&fba]( asset_dynamic_data_object& _core_dd )
      {
         _core_dd.current_supply -= fba.accumulated_fba_fees;
      } );
      db.modify( fba, []( fba_accumulator_object& _fba )
      {
         _fba.accumulated_fba_fees = 0;
      } );
      return;
   }

   fc::uint128_t buyback_amount_128 = fba.accumulated_fba_fees.value;
   buyback_amount_128 *= designated_asset_buyback_pct;
   buyback_amount_128 /= GRAPHENE_100_PERCENT;
   share_type buyback_amount = static_cast<uint64_t>(buyback_amount_128);

   fc::uint128_t issuer_amount_128 = fba.accumulated_fba_fees.value;
   issuer_amount_128 *= designated_asset_issuer_pct;
   issuer_amount_128 /= GRAPHENE_100_PERCENT;
   share_type issuer_amount = static_cast<uint64_t>(issuer_amount_128);

   // this assert should never fail
   FC_ASSERT( buyback_amount + issuer_amount <= fba.accumulated_fba_fees );

   share_type network_amount = fba.accumulated_fba_fees - (buyback_amount + issuer_amount);

   const asset_object& designated_asset = (*fba.designated_asset)(db);

   if( network_amount != 0 )
   {
      db.modify( core_dd, [&]( asset_dynamic_data_object& _core_dd )
      {
         _core_dd.current_supply -= network_amount;
      } );
   }

   fba_distribute_operation vop;
   vop.account_id = *designated_asset.buyback_account;
   vop.fba_id = fba.id;
   vop.amount = buyback_amount;
   if( vop.amount != 0 )
   {
      db.adjust_balance( *designated_asset.buyback_account, asset(buyback_amount) );
      db.push_applied_operation(vop);
   }

   vop.account_id = designated_asset.issuer;
   vop.fba_id = fba.id;
   vop.amount = issuer_amount;
   if( vop.amount != 0 )
   {
      db.adjust_balance( designated_asset.issuer, asset(issuer_amount) );
      db.push_applied_operation(vop);
   }

   db.modify( fba, []( fba_accumulator_object& _fba )
   {
      _fba.accumulated_fba_fees = 0;
   } );
}

void distribute_fba_balances( database& db )
{
   constexpr uint16_t twenty = 20;
   constexpr uint16_t twenty_percent = twenty * GRAPHENE_1_PERCENT;
   constexpr uint16_t  sixty = 60;
   constexpr uint16_t sixty_percent  =  sixty * GRAPHENE_1_PERCENT;
   split_fba_balance( db, fba_accumulator_id_transfer_to_blind  , twenty_percent, sixty_percent, twenty_percent );
   split_fba_balance( db, fba_accumulator_id_blind_transfer     , twenty_percent, sixty_percent, twenty_percent );
   split_fba_balance( db, fba_accumulator_id_transfer_from_blind, twenty_percent, sixty_percent, twenty_percent );
}

void create_buyback_orders( database& db )
{
   const auto& bbo_idx = db.get_index_type< buyback_index >().indices().get<by_id>();
   const auto& bal_idx = db.get_index_type< primary_index< account_balance_index > >()
                           .get_secondary_index< balances_by_account_index >();

   for( const buyback_object& bbo : bbo_idx )
   {
      const asset_object& asset_to_buy = bbo.asset_to_buy(db);
      assert( asset_to_buy.buyback_account.valid() );

      const account_object& buyback_account = (*(asset_to_buy.buyback_account))(db);

      if( !buyback_account.allowed_assets.valid() )
      {
         wlog( "skipping buyback account ${b} at block ${n} because allowed_assets does not exist",
               ("b", buyback_account)("n", db.head_block_num()) );
         continue;
      }

      for( const auto& entry : bal_idx.get_account_balances( buyback_account.get_id() ) )
      {
         const auto* it = entry.second;
         asset_id_type asset_to_sell = it->asset_type;
         share_type amount_to_sell = it->balance;
         if( asset_to_sell == asset_to_buy.id )
            continue;
         if( amount_to_sell == 0 )
            continue;
         if( buyback_account.allowed_assets->find( asset_to_sell ) == buyback_account.allowed_assets->end() )
         {
            wlog( "buyback account ${b} not selling disallowed holdings of asset ${a} at block ${n}",
                  ("b", buyback_account)("a", asset_to_sell)("n", db.head_block_num()) );
            continue;
         }

         try
         {
            transaction_evaluation_state buyback_context(&db);
            buyback_context.skip_fee_schedule_check = true;

            limit_order_create_operation create_vop;
            create_vop.fee = asset( 0, asset_id_type() );
            create_vop.seller = buyback_account.id;
            create_vop.amount_to_sell = asset( amount_to_sell, asset_to_sell );
            create_vop.min_to_receive = asset( 1, asset_to_buy.get_id() );
            create_vop.expiration = time_point_sec::maximum();
            create_vop.fill_or_kill = false;

            limit_order_id_type order_id{ db.apply_operation( buyback_context, create_vop ).get< object_id_type >() };

            if( db.find( order_id ) != nullptr )
            {
               limit_order_cancel_operation cancel_vop;
               cancel_vop.fee = asset( 0, asset_id_type() );
               cancel_vop.order = order_id;
               cancel_vop.fee_paying_account = buyback_account.id;

               db.apply_operation( buyback_context, cancel_vop );
            }
         }
         catch( const fc::exception& e )
         {
            // we can in fact get here,
            // e.g. if asset issuer of buy/sell asset blacklists/whitelists the buyback account
            wlog( "Skipping buyback processing selling ${as} for ${ab} for buyback account ${b} at block ${n}; "
                  "exception was ${e}",
                  ("as", asset_to_sell)("ab", asset_to_buy)("b", buyback_account)
                  ("n", db.head_block_num())("e", e.to_detail_string()) );
            continue;
         }
      }
   }
   return;
}

void deprecate_annual_members( database& db )
{
   const auto& account_idx = db.get_index_type<account_index>().indices().get<by_id>();
   fc::time_point_sec now = db.head_block_time();
   for( const account_object& acct : account_idx )
   {
      try
      {
         transaction_evaluation_state upgrade_context(&db);
         upgrade_context.skip_fee_schedule_check = true;

         if( acct.is_annual_member( now ) )
         {
            account_upgrade_operation upgrade_vop;
            upgrade_vop.fee = asset( 0, asset_id_type() );
            upgrade_vop.account_to_upgrade = acct.id;
            upgrade_vop.upgrade_to_lifetime_member = true;
            db.apply_operation( upgrade_context, upgrade_vop );
         }
      }
      catch( const fc::exception& e )
      {
         // we can in fact get here, e.g. if asset issuer of buy/sell asset blacklists/whitelists the buyback account
         wlog( "Skipping annual member deprecate processing for account ${a} (${an}) at block ${n}; exception was ${e}",
               ("a", acct.id)("an", acct.name)("n", db.head_block_num())("e", e.to_detail_string()) );
         continue;
      }
   }
   return;
}

void database::process_bids( const asset_bitasset_data_object& bad )
{
   if( bad.is_prediction_market || bad.current_feed.settlement_price.is_null() )
      return;

   asset_id_type to_revive_id = bad.asset_id;
   const asset_object& to_revive = to_revive_id( *this );
   const asset_dynamic_data_object& bdd = to_revive.dynamic_data( *this );

   if( 0 == bdd.current_supply ) // shortcut
   {
      _cancel_bids_and_revive_mpa( to_revive, bad );
      return;
   }

   bool after_hf_core_2290 = HARDFORK_CORE_2290_PASSED( get_dynamic_global_properties().next_maintenance_time );

   const auto& bid_idx = get_index_type< collateral_bid_index >().indices().get<by_price>();
   const auto start = bid_idx.lower_bound( to_revive_id );
   auto end = bid_idx.upper_bound( to_revive_id );

   share_type covered = 0;
   auto itr = start;
   auto revive_ratio = after_hf_core_2290 ? bad.current_feed.initial_collateral_ratio
                                          : bad.current_feed.maintenance_collateral_ratio;
   while( covered < bdd.current_supply && itr != end )
   {
      const collateral_bid_object& bid = *itr;
      asset debt_in_bid = bid.inv_swan_price.quote;
      if( debt_in_bid.amount > bdd.current_supply )
         debt_in_bid.amount = bdd.current_supply;
      asset total_collateral = debt_in_bid * bad.settlement_price;
      total_collateral += bid.inv_swan_price.base;
      price call_price = price::call_price( debt_in_bid, total_collateral, revive_ratio );
      if( ~call_price >= bad.current_feed.settlement_price ) break;
      covered += debt_in_bid.amount;
      ++itr;
   }
   if( covered < bdd.current_supply ) return;

   end = itr;
   share_type to_cover = bdd.current_supply;
   share_type remaining_fund = bad.settlement_fund;
   itr = start;
   while( itr != end )
   {
      const collateral_bid_object& bid = *itr;
      ++itr;
      asset debt_in_bid = bid.inv_swan_price.quote;
      if( debt_in_bid.amount > bdd.current_supply )
         debt_in_bid.amount = bdd.current_supply;
      share_type debt = debt_in_bid.amount;
      share_type collateral = (debt_in_bid * bad.settlement_price).amount;
      if( debt >= to_cover )
      {
         debt = to_cover;
         collateral = remaining_fund;
      }
      to_cover -= debt;
      remaining_fund -= collateral;
      execute_bid( bid, debt, collateral, bad.current_feed );
   }
   FC_ASSERT( remaining_fund == 0 );
   FC_ASSERT( to_cover == 0 );

   _cancel_bids_and_revive_mpa( to_revive, bad );
}

/// Reset call_price of all call orders according to their remaining collateral and debt.
/// Do not update orders of prediction markets because we're sure they're up to date.
void update_call_orders_hf_343( database& db )
{
   // Update call_price
   wlog( "Updating all call orders for hardfork core-343 at block ${n}", ("n",db.head_block_num()) );
   asset_id_type current_asset;
   const asset_bitasset_data_object* abd = nullptr;
   // by_collateral index won't change after call_price updated, so it's safe to iterate
   for( const auto& call_obj : db.get_index_type<call_order_index>().indices().get<by_collateral>() )
   {
      if( current_asset != call_obj.debt_type() ) // debt type won't be asset_id_type(), abd will always get initialized
      {
         current_asset = call_obj.debt_type();
         abd = &current_asset(db).bitasset_data(db);
      }
      if( !abd || abd->is_prediction_market ) // nothing to do with PM's; check !abd just to be safe
         continue;
      db.modify( call_obj, [abd]( call_order_object& call ) {
         call.call_price  =  price::call_price( call.get_debt(), call.get_collateral(),
                                                abd->current_feed.maintenance_collateral_ratio );
      });
   }
   wlog( "Done updating all call orders for hardfork core-343 at block ${n}", ("n",db.head_block_num()) );
}

/// Reset call_price of all call orders to (1,1) since it won't be used in the future.
/// Update PMs as well.
void update_call_orders_hf_1270( database& db )
{
   // Update call_price
   for( const auto& call_obj : db.get_index_type<call_order_index>().indices().get<by_id>() )
   {
      db.modify( call_obj, []( call_order_object& call ) {
         call.call_price.base.amount = 1;
         call.call_price.quote.amount = 1;
      });
   }
}

/// Match call orders for all bitAssets, including PMs.
void match_call_orders( database& db )
{
   // Match call orders
   wlog( "Matching call orders at block ${n}", ("n",db.head_block_num()) );
   const auto& asset_idx = db.get_index_type<asset_index>().indices().get<by_type>();
   auto itr = asset_idx.lower_bound( true /** market issued */ );
   auto itr_end = asset_idx.end();
   while( itr != itr_end )
   {
      const asset_object& a = *itr;
      ++itr;
      // be here, next_maintenance_time should have been updated already
      db.check_call_orders( a ); // allow black swan, and call orders are taker
   }
   wlog( "Done matching call orders at block ${n}", ("n",db.head_block_num()) );
}

void database::process_bitassets()
{
   time_point_sec head_time = head_block_time();
   uint32_t head_epoch_seconds = head_time.sec_since_epoch();
   bool after_hf_core_518 = ( head_time >= HARDFORK_CORE_518_TIME ); // clear expired feeds

   const auto& update_bitasset = [this,&head_time,head_epoch_seconds,after_hf_core_518]
                                 ( asset_bitasset_data_object &o )
   {
      o.force_settled_volume = 0; // Reset all BitAsset force settlement volumes to zero

      // clear expired feeds if smartcoin (witness_fed or committee_fed) && check overflow
      if( after_hf_core_518 && o.options.feed_lifetime_sec < head_epoch_seconds
            && ( 0 != ( o.asset_id(*this).options.flags & ( witness_fed_asset | committee_fed_asset ) ) ) )
      {
         fc::time_point_sec calculated = head_time - o.options.feed_lifetime_sec;
         auto itr = o.feeds.rbegin();
         auto end = o.feeds.rend();
         while( itr != end ) // loop feeds
         {
            auto feed_time = itr->second.first;
            std::advance( itr, 1 );
            if( feed_time < calculated )
               o.feeds.erase( itr.base() ); // delete expired feed
         }
         // Note: we don't update current_feed here, and the update_expired_feeds() call is a bit too late,
         //       so theoretically there could be an inconsistency between active feeds and current_feed.
         //       And note that the next step "process_bids()" is based on current_feed.
      }
   };

   for( const auto& d : get_index_type<asset_bitasset_data_index>().indices() )
   {
      modify( d, update_bitasset );
      if( d.is_globally_settled() )
         process_bids(d);
   }
}

/****
 * @brief a one-time data process to correct max_supply
 *
 * NOTE: while exceeding max_supply happened in mainnet, it seemed to have corrected
 * itself before HF 1465. But this method must remain to correct some assets in testnet
 */
void process_hf_1465( database& db )
{
   // for each market issued asset
   const auto& asset_idx = db.get_index_type<asset_index>().indices().get<by_type>();
   auto asset_end = asset_idx.end();
   for( auto asset_itr = asset_idx.lower_bound(true); asset_itr != asset_end; ++asset_itr )
   {
      const auto& current_asset = *asset_itr;
      graphene::chain::share_type current_supply = current_asset.dynamic_data(db).current_supply;
      graphene::chain::share_type max_supply = current_asset.options.max_supply;
      if (current_supply > max_supply && max_supply != GRAPHENE_MAX_SHARE_SUPPLY)
      {
         wlog( "Adjusting max_supply of ${asset} because current_supply (${current_supply}) is greater than ${old}.",
               ("asset", current_asset.symbol)
               ("current_supply", current_supply.value)
               ("old", max_supply));
         db.modify<asset_object>( current_asset, [current_supply](asset_object& obj) {
            obj.options.max_supply = graphene::chain::share_type(std::min(current_supply.value,
                                                                          GRAPHENE_MAX_SHARE_SUPPLY));
         });
      }
   }
}

/****
 * @brief a one-time data process to correct current_supply of BTS token in the BitShares mainnet
 */
void process_hf_2103( database& db )
{
   const balance_object* bal = db.find( balance_id_type( HARDFORK_CORE_2103_BALANCE_ID ) );
   if( bal != nullptr && bal->balance.amount < 0 )
   {
      const asset_dynamic_data_object& ddo = bal->balance.asset_id(db).dynamic_data(db);
      db.modify<asset_dynamic_data_object>( ddo, [bal](asset_dynamic_data_object& obj) {
         obj.current_supply -= bal->balance.amount;
      });
      db.remove( *bal );
   }
}

static void update_bitasset_current_feeds(database& db)
{
   for( const auto& bitasset : db.get_index_type<asset_bitasset_data_index>().indices() )
   {
      db.update_bitasset_current_feed( bitasset );
   }
}

/******
 * @brief one-time data process for hard fork core-868-890
 *
 * Prior to hardfork 868, switching a bitasset's shorting asset would not reset its
 * feeds. This method will run at the hardfork time, and erase (or nullify) feeds
 * that have incorrect backing assets.
 * https://github.com/bitshares/bitshares-core/issues/868
 *
 * Prior to hardfork 890, changing a bitasset's feed expiration time would not
 * trigger a median feed update. This method will run at the hardfork time, and
 * correct all median feed data.
 * https://github.com/bitshares/bitshares-core/issues/890
 *
 * @param db the database
 */
// NOTE: Unable to remove this function for testnet nor mainnet. Unfortunately, bad
//       feeds were found.
void process_hf_868_890( database& db )
{
   // for each market issued asset
   const auto& asset_idx = db.get_index_type<asset_index>().indices().get<by_type>();
   auto asset_end = asset_idx.end();
   for( auto asset_itr = asset_idx.lower_bound(true); asset_itr != asset_end; ++asset_itr )
   {
      const auto& current_asset = *asset_itr;
      // Incorrect witness & committee feeds can simply be removed.
      // For non-witness-fed and non-committee-fed assets, set incorrect
      // feeds to price(), since we can't simply remove them. For more information:
      // https://github.com/bitshares/bitshares-core/pull/832#issuecomment-384112633
      bool is_witness_or_committee_fed = false;
      if ( current_asset.options.flags & ( witness_fed_asset | committee_fed_asset ) )
         is_witness_or_committee_fed = true;

      // for each feed
      const asset_bitasset_data_object& bitasset_data = current_asset.bitasset_data(db);
      auto itr = bitasset_data.feeds.begin();
      while( itr != bitasset_data.feeds.end() )
      {
         // If the feed is invalid
         if ( itr->second.second.settlement_price.quote.asset_id != bitasset_data.options.short_backing_asset
               && ( is_witness_or_committee_fed || itr->second.second.settlement_price != price() ) )
         {
            db.modify( bitasset_data, [&itr, is_witness_or_committee_fed]( asset_bitasset_data_object& obj )
            {
               if( is_witness_or_committee_fed )
               {
                  // erase the invalid feed
                  itr = obj.feeds.erase(itr);
               }
               else
               {
                  // nullify the invalid feed
                  obj.feeds[itr->first].second.settlement_price = price();
                  ++itr;
               }
            });
         }
         else
         {
            // Feed is valid. Skip it.
            ++itr;
         }
      } // end loop of each feed

      // always update the median feed due to https://github.com/bitshares/bitshares-core/issues/890
      db.update_bitasset_current_feed( bitasset_data );
      // NOTE: Normally we should call check_call_orders() after called update_bitasset_current_feed(), but for
      // mainnet actually check_call_orders() would do nothing, so we skipped it for better performance.

   } // for each market issued asset
}


/**
 * @brief Remove any custom active authorities whose expiration dates are in the past
 * @param db A mutable database reference
 */
void delete_expired_custom_auths( database& db )
{
   const auto& index = db.get_index_type<custom_authority_index>().indices().get<by_expiration>();
   while (!index.empty() && index.begin()->valid_to < db.head_block_time())
      db.remove(*index.begin());
}

/// A one-time data process to set values of existing liquid tickets to zero.
void process_hf_2262( database& db )
{
   for( const auto& ticket_obj : db.get_index_type<ticket_index>().indices().get<by_id>() )
   {
      if( ticket_obj.current_type != liquid ) // only update liquid tickets
         continue;
      db.modify( db.get_account_stats_by_owner( ticket_obj.account ), [&ticket_obj](account_statistics_object& aso) {
         aso.total_pol_value -= ticket_obj.value;
      });
      db.modify( ticket_obj, []( ticket_object& t ) {
         t.value = 0;
      });
   }
}

/// A one-time data process to cancel all collateral bids for assets that disabled collateral bidding already
void process_hf_2281( database& db )
{
   const auto& bid_idx = db.get_index_type< collateral_bid_index >().indices().get<by_price>();
   auto bid_itr = bid_idx.begin();
   auto bid_end = bid_idx.end();

   asset_id_type current_asset_id;
   bool can_bid_collateral = true;

   while( bid_itr != bid_end )
   {
      const collateral_bid_object& bid = *bid_itr;
      ++bid_itr;
      if( current_asset_id != bid.inv_swan_price.quote.asset_id )
      {
         current_asset_id = bid.inv_swan_price.quote.asset_id;
         can_bid_collateral = current_asset_id(db).can_bid_collateral();
      }
      if( !can_bid_collateral )
         db.cancel_bid( bid );
   }

}

namespace detail {

   struct vote_recalc_times
   {
      time_point_sec full_power_time;
      time_point_sec zero_power_time;
   };

   struct vote_recalc_options
   {
      vote_recalc_options( uint32_t f, uint32_t d, uint32_t s )
      : full_power_seconds(f), recalc_steps(d), seconds_per_step(s)
      {
         total_recalc_seconds = ( recalc_steps - 1 ) * seconds_per_step; // should not overflow
         power_percents_to_subtract.reserve( recalc_steps - 1 );
         for( uint32_t i = 1; i < recalc_steps; ++i )
            // should not overflow
            power_percents_to_subtract.push_back( (uint16_t)( ( GRAPHENE_100_PERCENT * i ) / recalc_steps ) );
      }

      vote_recalc_times get_vote_recalc_times( const time_point_sec now ) const
      {
         return { now - full_power_seconds, now - full_power_seconds - total_recalc_seconds };
      }

      uint32_t full_power_seconds;
      uint32_t recalc_steps; // >= 1
      uint32_t seconds_per_step;
      uint32_t total_recalc_seconds;
      vector<uint16_t> power_percents_to_subtract;

      static const vote_recalc_options& witness();
      static const vote_recalc_options& committee();
      static const vote_recalc_options& worker();
      static const vote_recalc_options& delegator();

      // return the stake that is "recalced to X"
      uint64_t get_recalced_voting_stake( const uint64_t stake, const time_point_sec last_vote_time,
                                         const vote_recalc_times& recalc_times ) const
      {
         if( last_vote_time > recalc_times.full_power_time )
            return stake;
         if( last_vote_time <= recalc_times.zero_power_time )
            return 0;
         uint32_t diff = recalc_times.full_power_time.sec_since_epoch() - last_vote_time.sec_since_epoch();
         uint32_t steps_to_subtract_minus_1 = diff / seconds_per_step;
         fc::uint128_t stake_to_subtract( stake );
         stake_to_subtract *= power_percents_to_subtract[steps_to_subtract_minus_1];
         stake_to_subtract /= GRAPHENE_100_PERCENT;
         return stake - static_cast<uint64_t>(stake_to_subtract);
      }
   };

   const vote_recalc_options& vote_recalc_options::witness()
   {
      static const vote_recalc_options o( 360*86400, 8, 45*86400 );
      return o;
   }
   const vote_recalc_options& vote_recalc_options::committee()
   {
      static const vote_recalc_options o( 360*86400, 8, 45*86400 );
      return o;
   }
   const vote_recalc_options& vote_recalc_options::worker()
   {
      static const vote_recalc_options o( 360*86400, 8, 45*86400 );
      return o;
   }
   const vote_recalc_options& vote_recalc_options::delegator()
   {
      static const vote_recalc_options o( 360*86400, 8, 45*86400 );
      return o;
   }
}

void database::perform_chain_maintenance( const signed_block& next_block )
{
   const auto& gpo = get_global_properties();
   const auto& dgpo = get_dynamic_global_properties();
   auto last_vote_tally_time = head_block_time();

   distribute_fba_balances(*this);
   create_buyback_orders(*this);

   struct vote_tally_helper {
      database& d;
      const global_property_object& props;
      const dynamic_global_property_object& dprops;
      const time_point_sec now;
      const bool hf2103_passed;
      const bool hf2262_passed;
      const bool pob_activated;
      const size_t two = 2;
      const size_t vid_committee = static_cast<size_t>( vote_id_type::committee ); // 0
      const size_t vid_witness = static_cast<size_t>( vote_id_type::witness ); // 1
      const size_t vid_worker = static_cast<size_t>( vote_id_type::worker ); // 2

      optional<detail::vote_recalc_times> witness_recalc_times;
      optional<detail::vote_recalc_times> committee_recalc_times;
      optional<detail::vote_recalc_times> worker_recalc_times;
      optional<detail::vote_recalc_times> delegator_recalc_times;

      explicit vote_tally_helper( database& db )
         : d(db), props( d.get_global_properties() ), dprops( d.get_dynamic_global_properties() ),
           now( d.head_block_time() ), hf2103_passed( HARDFORK_CORE_2103_PASSED( now ) ),
           hf2262_passed( HARDFORK_CORE_2262_PASSED( now ) ),
           pob_activated( dprops.total_pob > 0 || dprops.total_inactive > 0 )
      {
         d._vote_tally_buffer.resize( props.next_available_vote_id, 0 );
         d._witness_count_histogram_buffer.resize( (props.parameters.maximum_witness_count / two) + 1, 0 );
         d._committee_count_histogram_buffer.resize( (props.parameters.maximum_committee_count / two) + 1, 0 );
         d._total_voting_stake[vid_committee] = 0;
         d._total_voting_stake[vid_witness] = 0;
         if( hf2103_passed )
         {
            witness_recalc_times   = detail::vote_recalc_options::witness().get_vote_recalc_times( now );
            committee_recalc_times = detail::vote_recalc_options::committee().get_vote_recalc_times( now );
            worker_recalc_times    = detail::vote_recalc_options::worker().get_vote_recalc_times( now );
            delegator_recalc_times = detail::vote_recalc_options::delegator().get_vote_recalc_times( now );
         }
      }

      void operator()( const account_object& stake_account, const account_statistics_object& stats )
      {
         // PoB activation
         if( pob_activated && stats.total_core_pob == 0 && stats.total_core_inactive == 0 )
            return;

         if( props.parameters.count_non_member_votes || stake_account.is_member( now ) )
         {
            // There may be a difference between the account whose stake is voting and the one specifying opinions.
            // Usually they're the same, but if the stake account has specified a voting_account, that account is the
            // one specifying the opinions.
            bool directly_voting = ( stake_account.options.voting_account == GRAPHENE_PROXY_TO_SELF_ACCOUNT );
            const account_object& opinion_account = ( directly_voting ? stake_account
                                                      : d.get(stake_account.options.voting_account) );

            std::array<uint64_t,3> voting_stake; // 0=committee, 1=witness, 2=worker, as in vote_id_type::vote_type
            uint64_t num_committee_voting_stake; // number of committee members
            voting_stake[vid_worker] = pob_activated ? 0 : stats.total_core_in_orders.value;
            voting_stake[vid_worker] += ( !hf2262_passed && stake_account.cashback_vb.valid() ) ?
                                             (*stake_account.cashback_vb)(d).balance.amount.value : 0;
            voting_stake[vid_worker] += hf2262_passed ? 0 : stats.core_in_balance.value;

            // voting power stats
            uint64_t vp_all = 0;       ///< all voting power.
            ///  the voting power of the proxy, if there is no attenuation, it is equal to vp_all.
            uint64_t vp_active = 0;
            uint64_t vp_committee = 0; ///< the final voting power for the committees.
            uint64_t vp_witness = 0;   ///< the final voting power for the witnesses.
            uint64_t vp_worker = 0;    ///< the final voting power for the workers.

            //PoB
            const uint64_t pol_amount = stats.total_core_pol.value;
            const uint64_t pol_value = stats.total_pol_value.value;
            const uint64_t pob_amount = stats.total_core_pob.value;
            const uint64_t pob_value = stats.total_pob_value.value;
            if( 0 == pob_amount )
            {
               voting_stake[vid_worker] += pol_value;
            }
            else if( 0 == pol_amount ) // and pob_amount > 0
            {
               if( pob_amount <= voting_stake[vid_worker] )
               {
                  voting_stake[vid_worker] += ( pob_value - pob_amount );
               }
               else
               {
                  auto base_value = ( static_cast<fc::uint128_t>( voting_stake[vid_worker] ) * pob_value )
                                    / pob_amount;
                  voting_stake[vid_worker] = static_cast<uint64_t>( base_value );
               }
            }
            else if( pob_amount <= pol_amount ) // pob_amount > 0 && pol_amount > 0
            {
               auto base_value = ( static_cast<fc::uint128_t>( pob_value ) * pol_value ) / pol_amount;
               auto diff_value = ( static_cast<fc::uint128_t>( pob_amount ) * pol_value ) / pol_amount;
               base_value += ( pol_value - diff_value );
               voting_stake[vid_worker] += static_cast<uint64_t>( base_value );
            }
            else // pob_amount > pol_amount > 0
            {
               auto base_value = ( static_cast<fc::uint128_t>( pol_value ) * pob_value ) / pob_amount;
               fc::uint128_t diff_amount = pob_amount - pol_amount;
               if( diff_amount <= voting_stake[vid_worker] )
               {
                  auto diff_value = ( static_cast<fc::uint128_t>( pol_amount ) * pob_value ) / pob_amount;
                  base_value += ( pob_value - diff_value );
                  voting_stake[vid_worker] += static_cast<uint64_t>( base_value - diff_amount );
               }
               else // diff_amount > voting_stake[vid_worker]
               {
                  base_value += ( static_cast<fc::uint128_t>( voting_stake[vid_worker] ) * pob_value ) / pob_amount;
                  voting_stake[vid_worker] = static_cast<uint64_t>( base_value );
               }
            }

            // Shortcut
            if( 0 == voting_stake[vid_worker] )
               return;

            const auto& opinion_account_stats = ( directly_voting ? stats : opinion_account.statistics( d ) );

            // Recalculate votes
            if( !hf2103_passed )
            {
               voting_stake[vid_committee] = voting_stake[vid_worker];
               voting_stake[vid_witness]   = voting_stake[vid_worker];
               num_committee_voting_stake  = voting_stake[vid_worker];
               vp_all       = voting_stake[vid_worker];
               vp_active    = voting_stake[vid_worker];
               vp_committee = voting_stake[vid_worker];
               vp_witness   = voting_stake[vid_worker];
               vp_worker    = voting_stake[vid_worker];
            }
            else
            {
               vp_all = voting_stake[vid_worker];
               vp_active = voting_stake[vid_worker];
               if( !directly_voting )
               {
                  voting_stake[vid_worker] = detail::vote_recalc_options::delegator().get_recalced_voting_stake(
                     voting_stake[vid_worker], stats.last_vote_time, *delegator_recalc_times );
                  vp_active = voting_stake[vid_worker];
               }
               voting_stake[vid_witness] = detail::vote_recalc_options::witness().get_recalced_voting_stake(
                  voting_stake[vid_worker], opinion_account_stats.last_vote_time, *witness_recalc_times );
               vp_witness = voting_stake[vid_witness];
               voting_stake[vid_committee] = detail::vote_recalc_options::committee().get_recalced_voting_stake(
                  voting_stake[vid_worker], opinion_account_stats.last_vote_time, *committee_recalc_times );
               vp_committee = voting_stake[vid_committee];
               num_committee_voting_stake = voting_stake[vid_committee];
               if( opinion_account.num_committee_voted > 1 )
                  voting_stake[vid_committee] /= opinion_account.num_committee_voted;
               voting_stake[vid_worker] = detail::vote_recalc_options::worker().get_recalced_voting_stake(
                  voting_stake[vid_worker], opinion_account_stats.last_vote_time, *worker_recalc_times );
               vp_worker = voting_stake[vid_worker];
            }

            // update voting power
            d.modify( opinion_account_stats, [vp_all,vp_active,vp_committee,vp_witness,vp_worker,this]
                                             ( account_statistics_object& update_stats ) {
               if (update_stats.vote_tally_time != now)
               {
                  update_stats.vp_all = vp_all;
                  update_stats.vp_active = vp_active;
                  update_stats.vp_committee = vp_committee;
                  update_stats.vp_witness = vp_witness;
                  update_stats.vp_worker = vp_worker;
                  update_stats.vote_tally_time = now;
               }
               else
               {
                  update_stats.vp_all += vp_all;
                  update_stats.vp_active += vp_active;
                  update_stats.vp_committee += vp_committee;
                  update_stats.vp_witness += vp_witness;
                  update_stats.vp_worker += vp_worker;
               }
            });

            for( vote_id_type id : opinion_account.options.votes )
            {
               uint32_t offset = id.instance();
               uint32_t type = std::min( id.type(), vote_id_type::vote_type::worker ); // cap the data
               // if they somehow managed to specify an illegal offset, ignore it.
               if( offset < d._vote_tally_buffer.size() )
                  d._vote_tally_buffer[offset] += voting_stake[type];
            }

            // votes for a number greater than maximum_witness_count are skipped here
            if( voting_stake[vid_witness] > 0
                  && opinion_account.options.num_witness <= props.parameters.maximum_witness_count )
            {
               uint16_t offset = opinion_account.options.num_witness / two;
               d._witness_count_histogram_buffer[offset] += voting_stake[vid_witness];
            }
            // votes for a number greater than maximum_committee_count are skipped here
            if( num_committee_voting_stake > 0
                  && opinion_account.options.num_committee <= props.parameters.maximum_committee_count )
            {
               uint16_t offset = opinion_account.options.num_committee / two;
               d._committee_count_histogram_buffer[offset] += num_committee_voting_stake;
            }

            d._total_voting_stake[vid_committee] += num_committee_voting_stake;
            d._total_voting_stake[vid_witness] += voting_stake[vid_witness];
         }
      }
   };

   vote_tally_helper tally_helper(*this);

   perform_account_maintenance( tally_helper );

   struct clear_canary {
      explicit clear_canary(vector<uint64_t>& target): target(target){}
      clear_canary( const clear_canary& ) = delete;
      ~clear_canary() { target.clear(); }
   private:
      vector<uint64_t>& target;
   };
   clear_canary a(_witness_count_histogram_buffer);
   clear_canary b(_committee_count_histogram_buffer);
   clear_canary c(_vote_tally_buffer);

   update_top_n_authorities(*this);
   update_active_witnesses();
   update_active_committee_members();
   update_worker_votes();

   modify(gpo, [&dgpo, &next_block, this](global_property_object& p) {
      // Remove scaling of account registration fee
      // The shift count is a uint64_t product and can exceed the width of the
      // shifted type (a value of 364 was observed on mainnet genesis). Mask it
      // to 63 to reproduce the effective 64-bit shift count deterministically
      // instead of invoking undefined behavior.
      p.parameters.get_mutable_fees().get<account_create_operation>().basic_fee >>=
            (p.parameters.account_fee_scale_bitshifts *
             (dgpo.accounts_registered_this_interval / p.parameters.accounts_per_fee_scale)) & 63;

      if( p.pending_parameters )
      {
         p.parameters = std::move(*p.pending_parameters);
         p.pending_parameters.reset();
         // Stamp the immutable activation height/time once when the one-way
         // serialization latch or emergency sunset is first promoted. This
         // block (next_block) was generated and stored under the previous
         // parameters, so the first current-format block is the next one.
         // Do the write inside this modify call; a nested modify of the same
         // object would re-enter the undo session.
         const bool pq_now_active =
            p.parameters.get_pq_serialization_active() ||
            p.parameters.get_pq_emergency_sunset();
         if( pq_now_active )
         {
            if( p.pq_activation_time == 0 )
            {
               p.pq_activation_height = next_block.block_num() + 1;
               p.pq_activation_time = next_block.timestamp.sec_since_epoch();
            }
            if( p.parameters.get_pq_activation_block_num() == 0 )
            {
               p.parameters.extensions.value.pq_activation_block_num =
                  p.pq_activation_height;
            }
         }
      }
   });

   auto next_maintenance_time = dgpo.next_maintenance_time;
   auto maintenance_interval = gpo.parameters.maintenance_interval;

   if( next_maintenance_time <= next_block.timestamp )
   {
      if( 1 == next_block.block_num() )
         next_maintenance_time = time_point_sec() +
               (((next_block.timestamp.sec_since_epoch() / maintenance_interval) + 1) * maintenance_interval);
      else
      {
         // We want to find the smallest k such that next_maintenance_time + k * maintenance_interval > head_block_time()
         //  This implies k > ( head_block_time() - next_maintenance_time ) / maintenance_interval
         //
         // Let y be the right-hand side of this inequality, i.e.
         // y = ( head_block_time() - next_maintenance_time ) / maintenance_interval
         //
         // and let the fractional part f be y-floor(y).  Clearly 0 <= f < 1.
         // We can rewrite f = y-floor(y) as floor(y) = y-f.
         //
         // Clearly k = floor(y)+1 has k > y as desired.  Now we must
         // show that this is the least such k, i.e. k-1 <= y.
         //
         // But k-1 = floor(y)+1-1 = floor(y) = y-f <= y.
         // So this k suffices.
         //
         auto y = (head_block_time() - next_maintenance_time).to_seconds() / maintenance_interval;
         next_maintenance_time += (uint32_t)( (y+1) * maintenance_interval );
      }
   }

   if( (dgpo.next_maintenance_time < HARDFORK_613_TIME) && (next_maintenance_time >= HARDFORK_613_TIME) )
      deprecate_annual_members(*this);

   // To reset call_price of all call orders, then match by new rule, for hard fork core-343
   bool to_process_hf_343 = false;
   if( (dgpo.next_maintenance_time <= HARDFORK_CORE_343_TIME) && (next_maintenance_time > HARDFORK_CORE_343_TIME) )
      to_process_hf_343 = true;

   // Process inconsistent price feeds
   if( (dgpo.next_maintenance_time <= HARDFORK_CORE_868_890_TIME)
         && (next_maintenance_time > HARDFORK_CORE_868_890_TIME) )
      process_hf_868_890( *this );

   // To reset call_price of all call orders, then match by new rule, for hard fork core-1270
   bool to_process_hf_1270 = false;
   if( (dgpo.next_maintenance_time <= HARDFORK_CORE_1270_TIME) && (next_maintenance_time > HARDFORK_CORE_1270_TIME) )
      to_process_hf_1270 = true;

   // make sure current_supply is less than or equal to max_supply
   if ( dgpo.next_maintenance_time <= HARDFORK_CORE_1465_TIME && next_maintenance_time > HARDFORK_CORE_1465_TIME )
      process_hf_1465(*this);

   // Fix supply issue
   if ( dgpo.next_maintenance_time <= HARDFORK_CORE_2103_TIME && next_maintenance_time > HARDFORK_CORE_2103_TIME )
      process_hf_2103(*this);

   // Update tickets. Note: the new values will take effect only on the next maintenance interval
   if ( dgpo.next_maintenance_time <= HARDFORK_CORE_2262_TIME && next_maintenance_time > HARDFORK_CORE_2262_TIME )
      process_hf_2262(*this);

   // Cancel all collateral bids on assets which disabled collateral bidding already
   if ( dgpo.next_maintenance_time <= HARDFORK_CORE_2281_TIME && next_maintenance_time > HARDFORK_CORE_2281_TIME )
      process_hf_2281(*this);

   // To check call orders and potential match them with force settlements, for hard fork core-2481
   bool match_call_orders_for_hf_2481 = false;
   if( (dgpo.next_maintenance_time <= HARDFORK_CORE_2481_TIME) && (next_maintenance_time > HARDFORK_CORE_2481_TIME) )
      match_call_orders_for_hf_2481 = true;

   modify(dgpo, [last_vote_tally_time, next_maintenance_time](dynamic_global_property_object& d) {
      d.next_maintenance_time = next_maintenance_time;
      d.last_vote_tally_time = last_vote_tally_time;
      d.accounts_registered_this_interval = 0;
   });

   // We need to do it after updated next_maintenance_time, to apply new rules here, for hard fork core-343
   if( to_process_hf_343 )
   {
      update_call_orders_hf_343(*this);
      match_call_orders(*this);
   }

   // We need to do it after updated next_maintenance_time, to apply new rules here, for hard fork core-1270.
   if( to_process_hf_1270 )
   {
      update_call_orders_hf_1270(*this);
      update_bitasset_current_feeds(*this);
      match_call_orders(*this);
   }

   // We need to do it after updated next_maintenance_time, to apply new rules here, for hard fork core-2481
   if( match_call_orders_for_hf_2481 )
   {
      match_call_orders(*this);
   }

   process_bitassets();
   delete_expired_custom_auths(*this);

   // Phase 1: emit state anchor at maintenance boundary (§4.1, §4.3)
   if ( HARDFORK_ANCHOR_PASSED( head_block_time() ) )
      emit_state_anchor();

   // Phase 1/3: pin anchors whose challenge window elapsed without a valid
   // dispute (§5.2). A pinned anchor is the prerequisite for pruning below it
   // (invariant 4). A dispute clears is_final, so a disputed anchor never pins.
   if ( HARDFORK_ANCHOR_PASSED( head_block_time() ) )
   {
      const auto& anchor_idx = get_index_type< anchor_index >();
      std::vector< object_id_type > to_pin;
      for ( const auto& a : anchor_idx.indices() )
         if ( !a.is_pinned && a.is_final && head_block_num() > a.challenge_window_end )
            to_pin.push_back( a.id );
      for ( const auto& id : to_pin )
         modify( get< state_anchor_object >( id ),
                 []( state_anchor_object& a ) { a.is_pinned = true; } );
   }

   // Phase 3: prune below pinned anchors (opt-in, never mandatory)
   if ( pruning_enabled() )
   {
      if ( _rolling_window_days > 0 )
      {
         // Rolling window: recompute the effective pin from pinned anchors
         // at each maintenance boundary. Skip if no pinned anchor in window.
         uint32_t effective_pin =
            cse::compute_rolling_pin( *this, head_block_num(), _rolling_window_days );
         if ( effective_pin > 0 )
         {
            set_oldest_trusted_pin( effective_pin );
            prune_database();
         }
      }
      else
      {
         prune_database();
      }
   }
// G1 (STEALTH hardfork): record activation timestamps once, then reconcile
   // the blinded-supply shadow against live counters (auto-halt on divergence).
   // Both are internally gated on HARDFORK_STEALTH_PASSED (no-op pre-fork).
   stealth_maybe_record_activation( *this );
   stealth_reconcile_supplies( *this );

   // parity economics (BSIP-2 §2): review/report defaults, burn-ratio
   // alarms, skew histogram prune, snapshot refresh. Internally gated
   // post-STEALTH (no-op pre-fork).
   stealth_parity_maintenance( *this );

   // process_budget needs to run at the bottom because
   //   it needs to know the next_maintenance_time
   process_budget();
}

} }

namespace graphene { namespace chain {

// ---------------------------------------------------------------------------
// MMR root computation (§4.2).
// Builds MMR from CSE-1 state objects at annual pins.
// Returns zero hash if not at annual pin.
// ---------------------------------------------------------------------------
namespace {

/// Add all objects from one index to the MMR leaf vector.
/// Uses inspect_all_objects (available on both generic_index and simple_index).
/// Each object is CSE-1 encoded via the registered encoder, then its leaf
/// hash is computed as SHA256("BTS/CSE/1" || space || type || instance || body).
template<typename IndexType>
void add_index_mmr_leaves(database& db,
                          std::vector<graphene::chain::cse::mmr_leaf>& leaves) {
   const auto& idx = db.get_index_type<IndexType>();
   const auto* codec = &graphene::chain::cse::cse_object_codec::instance();
   idx.inspect_all_objects([&](const graphene::db::object& obj) {
      const auto& typed_obj =
         static_cast<const typename IndexType::object_type&>(obj);
      const auto* encoder = codec->find_encoder(
         typed_obj.id.space(), typed_obj.id.type());
      if (!encoder) return;  // No encoder for this type; skip

      graphene::chain::cse::cse_encoder enc;
      (*encoder)(typed_obj, enc);
      const auto& body = enc.buffer();

      graphene::chain::cse::mmr_leaf leaf;
      leaf.space = typed_obj.id.space();
      leaf.type = typed_obj.id.type();
      leaf.instance = typed_obj.id.instance();
      leaf.hash = graphene::chain::cse::compute_leaf(
         typed_obj.id.space(), typed_obj.id.type(), typed_obj.id.instance(),
         body);
      leaves.push_back(leaf);
   });
}

} // anonymous namespace

static fc::sha256 compute_state_mmr_root(database& db) {
   // Check if annual pin using head_block_time()
   const auto& dgpo = db.get_dynamic_global_properties();
   fc::time_point_sec next_maint = dgpo.next_maintenance_time;
   fc::time_point_sec head_time = db.head_block_time();

   // Annual pin: check if the maintenance boundary crosses a year boundary
   uint32_t head_year = head_time.sec_since_epoch() / (365 * 24 * 60 * 60);
   uint32_t maint_year = next_maint.sec_since_epoch() / (365 * 24 * 60 * 60);
   bool is_annual_pin = (maint_year > head_year);

   if (!is_annual_pin) {
      return fc::sha256();
   }

   // Collect all MMR leaves from include-set object types.
   // Leaves are sorted by (space, type, instance) before pushing to the MMR
   // so the root is deterministic regardless of index iteration order.
   std::vector<graphene::chain::cse::mmr_leaf> leaves;

   // Dispatch each include-set (space, type) to its database index.
   // Since get_index_type is a template, we switch on (space << 8 | type)
   // and call the appropriate instantiation of add_index_mmr_leaves.
   auto dispatch = [&](uint8_t space, uint8_t type) {
         uint32_t key = ((uint32_t)space << 8) | type;
         switch (key) {
            // Protocol space (1.x)
            case (1 << 8) | 2:  add_index_mmr_leaves<account_index>(db, leaves); break;
            case (1 << 8) | 3:  add_index_mmr_leaves<asset_index>(db, leaves); break;
            case (1 << 8) | 4:  add_index_mmr_leaves<force_settlement_index>(db, leaves); break;
            case (1 << 8) | 5:  add_index_mmr_leaves<committee_member_index>(db, leaves); break;
            case (1 << 8) | 6:  add_index_mmr_leaves<witness_index>(db, leaves); break;
            case (1 << 8) | 7:  add_index_mmr_leaves<limit_order_index>(db, leaves); break;
            case (1 << 8) | 8:  add_index_mmr_leaves<call_order_index>(db, leaves); break;
            case (1 << 8) | 10: add_index_mmr_leaves<proposal_index>(db, leaves); break;
            case (1 << 8) | 12: add_index_mmr_leaves<withdraw_permission_index>(db, leaves); break;
            case (1 << 8) | 13: add_index_mmr_leaves<vesting_balance_index>(db, leaves); break;
            case (1 << 8) | 14: add_index_mmr_leaves<worker_index>(db, leaves); break;
            case (1 << 8) | 15: add_index_mmr_leaves<balance_index>(db, leaves); break;
            case (1 << 8) | 16: add_index_mmr_leaves<htlc_index>(db, leaves); break;
            case (1 << 8) | 17: add_index_mmr_leaves<custom_authority_index>(db, leaves); break;
            case (1 << 8) | 18: add_index_mmr_leaves<ticket_index>(db, leaves); break;
            case (1 << 8) | 19: add_index_mmr_leaves<liquidity_pool_index>(db, leaves); break;
            case (1 << 8) | 20: add_index_mmr_leaves<samet_fund_index>(db, leaves); break;
            case (1 << 8) | 21: add_index_mmr_leaves<credit_offer_index>(db, leaves); break;
            case (1 << 8) | 22: add_index_mmr_leaves<credit_deal_index>(db, leaves); break;

            // Implementation space (2.x)
            case (2 << 8) | 0:  add_index_mmr_leaves<simple_index<global_property_object>>(db, leaves); break;
            case (2 << 8) | 1:  add_index_mmr_leaves<simple_index<dynamic_global_property_object>>(db, leaves); break;
            case (2 << 8) | 3:  add_index_mmr_leaves<simple_index<asset_dynamic_data_object>>(db, leaves); break;
            case (2 << 8) | 4:  add_index_mmr_leaves<asset_bitasset_data_index>(db, leaves); break;
            case (2 << 8) | 5:  add_index_mmr_leaves<account_balance_index>(db, leaves); break;
            case (2 << 8) | 6:  add_index_mmr_leaves<account_stats_index>(db, leaves); break;
            case (2 << 8) | 8:  add_index_mmr_leaves<simple_index<block_summary_object>>(db, leaves); break;
            case (2 << 8) | 10: add_index_mmr_leaves<blinded_balance_index>(db, leaves); break;
            case (2 << 8) | 11: add_index_mmr_leaves<simple_index<chain_property_object>>(db, leaves); break;
            case (2 << 8) | 12: add_index_mmr_leaves<simple_index<witness_schedule_object>>(db, leaves); break;
            case (2 << 8) | 13: add_index_mmr_leaves<simple_index<budget_record_object>>(db, leaves); break;
            case (2 << 8) | 14: add_index_mmr_leaves<special_authority_index>(db, leaves); break;
            case (2 << 8) | 15: add_index_mmr_leaves<buyback_index>(db, leaves); break;
            case (2 << 8) | 16: add_index_mmr_leaves<simple_index<fba_accumulator_object>>(db, leaves); break;
            case (2 << 8) | 17: add_index_mmr_leaves<collateral_bid_index>(db, leaves); break;
            case (2 << 8) | 18: add_index_mmr_leaves<credit_deal_summary_index>(db, leaves); break;
            default:
               // Type not in include set or no index mapping; skip
               break;
         }
      };

      // Iterate the CSE include set and dispatch each type to its index.
      // The list mirrors cse_object_codec::include_set() (§2.1).
      static const std::vector<std::pair<uint8_t, uint8_t>> include_set = {
         // Protocol space (1.x): 1.2-1.22 excluding 1.0,1.1,1.9,1.11
         {1,2},{1,3},{1,4},{1,5},{1,6},{1,7},{1,8},{1,10},
         {1,12},{1,13},{1,14},{1,15},{1,16},{1,17},{1,18},{1,19},
         {1,20},{1,21},{1,22},
         // Implementation space (2.x): 2.0,2.1,2.3-2.6,2.8,2.10-2.18
         {2,0},{2,1},{2,3},{2,4},{2,5},{2,6},{2,8},{2,10},
         {2,11},{2,12},{2,13},{2,14},{2,15},{2,16},{2,17},{2,18}
      };
      for (const auto& st : include_set) {
         dispatch(st.first, st.second);
      }

   // Sort leaves by (space, type, instance) for deterministic MMR root
   std::sort(leaves.begin(), leaves.end());

   // Build MMR from sorted leaves
   graphene::chain::cse::state_mmr mmr;
   for (const auto& leaf : leaves) {
      mmr.push_leaf(leaf);
   }

   return mmr.root();
}

// Compute H(anchor_record_v1) for anchor chaining (§4.3, P1-8).
// Domain-separated hash of the serialized anchor record.
fc::sha256 anchor_record_hash(const protocol::anchor_record_v1& record) {
   fc::sha256::encoder enc;
   enc.write("BTS/ANCHOR/1", 12);
   enc.write((const char*)&record.cse_version, 1);
   enc.write((const char*)&record.anchor_version, 1);
   enc.write((const char*)&record.anchor_height, 4);
   enc.write((const char*)&record.anchor_block_id, sizeof(fc::ripemd160));
   enc.write(record.state_muhash.data(), record.state_muhash.data_size());
   enc.write(record.state_mmr_root.data(), record.state_mmr_root.data_size());
   enc.write((const char*)&record.object_count, 8);
   enc.write(record.prev_anchor_hash.data(), record.prev_anchor_hash.data_size());
   enc.write((const char*)&record.attestation_height, 4);
   return enc.result();
}

// Build a single authoritative anchor_record_v1 from chain state (§4.3).
// Used by both block production (db_block.cpp) and maintenance (emit_state_anchor).
protocol::anchor_record_v1 make_anchor_record(database& db) {
   protocol::anchor_record_v1 record;
   record.cse_version = 1;
   record.anchor_version = 1;
   record.anchor_height = db.head_block_num();
   record.anchor_block_id = fc::ripemd160( db.head_block_id() );
   record.state_muhash = fc::sha256(); // zero until CSE-1 object encoders produce a real digest
   record.state_mmr_root = compute_state_mmr_root(db);
   record.object_count = 0; // will be populated when object encoders are wired
   record.attestation_height = 0; // set when 2/3 attestations collected

   // Chain to the previous anchor (§4.3, P1-8).
   const auto& anchor_idx = db.get_index_type< anchor_index >();
   if ( !anchor_idx.indices().empty() ) {
      auto itr = anchor_idx.indices().rbegin();
      record.prev_anchor_hash = anchor_record_hash(itr->anchor_record);
   } else {
      record.prev_anchor_hash = fc::sha256();
   }

   return record;
}

void database::emit_state_anchor()
{
   // Only emit after Phase 1 hardfork
   FC_ASSERT( HARDFORK_ANCHOR_PASSED( head_block_time() ),
              "State anchor emission requires Phase 1 hardfork" );

   // Build the anchor record using the shared builder (§4.3, P1-7).
   // This ensures block production and maintenance produce identical records.
   protocol::anchor_record_v1 record = make_anchor_record(*this);

   // Snapshot the active witness schedule at anchor_height for the 2/3
   // attestation threshold check (§5.1, P1-6).
   const auto& wits = get_index_type< witness_index >().indices();
   flat_set<witness_id_type> active_witnesses;
   for ( const auto& w : wits )
      active_witnesses.insert( w.get_id() );

   // Challenge window: anchor is provisional for ANCHOR_CHALLENGE_WINDOW
   // blocks after creation (§5.2, P1-3).
   uint32_t challenge_end = head_block_num() + ANCHOR_CHALLENGE_WINDOW;

   // Create the anchor object (§4.3)
   create< state_anchor_object >( [&]( state_anchor_object& a ) {
      a.anchor_record = record;
      a.attesting_witnesses.clear();
      a.active_witnesses = active_witnesses;
      a.is_final = false;
      a.is_pinned = false;
      a.challenge_window_end = challenge_end;
      a.creation_height = head_block_num();
   });
}

} } // namespace graphene::chain
