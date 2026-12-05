/*
 * Copyright (c) 2026 BitShares contributors.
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
#include <graphene/chain/pq_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/pq_recovery_object.hpp>
#include <graphene/chain/pq_rules.hpp>

namespace graphene { namespace chain {

void_result pending_change_cancel_evaluator::do_evaluate( const pending_change_cancel_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   _change = &op.change( d );
   FC_ASSERT( _change->account == op.account, "The pending change belongs to another account" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result pending_change_cancel_evaluator::do_apply( const pending_change_cancel_operation& op )
{ try {
   db().remove( *_change );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result witness_update_pq_keys_evaluator::do_evaluate( const witness_update_pq_keys_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   FC_ASSERT( op.witness( d ).witness_account == op.witness_account, "The witness belongs to another account" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result witness_update_pq_keys_evaluator::do_apply( const witness_update_pq_keys_operation& op )
{ try {
   database& d = db();
   d.modify( op.witness( d ), [&op]( witness_object& w ) {
      w.pq_signing_keys = op.pq_signing_keys;
   } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_commitment_confirm_evaluator::do_evaluate( const recovery_commitment_confirm_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   const account_object& a = op.account( d );
   FC_ASSERT( is_set( a.recovery_commitment ) && !a.recovery_confirmed, "No unconfirmed recovery commitment" );
   const auto get_active = [&d]( account_id_type id ) -> const authority* {
      const auto* acc = d.find( id );
      return acc ? &acc->active : nullptr;
   };
   FC_ASSERT( is_dual_family_authority( a.owner, get_active, d.get_global_properties().parameters.max_authority_depth ),
              "Only a dual-family owner authority can confirm a recovery commitment" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_commitment_confirm_evaluator::do_apply( const recovery_commitment_confirm_operation& op )
{ try {
   database& d = db();
   d.modify( op.account( d ), []( account_object& a ) { a.recovery_confirmed = true; } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

namespace {
   const pq_recovery_object* find_recovery( const database& d, account_id_type account )
   {
      const auto& idx = d.get_index_type<pq_recovery_index>().indices().get<by_account>();
      const auto itr = idx.find( account );
      return itr == idx.end() ? nullptr : &*itr;
   }
}

void_result account_recovery_evaluator::do_evaluate( const account_recovery_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   const account_object& a = op.account( d );
   FC_ASSERT( a.has_confirmed_recovery(), "The account has no confirmed recovery commitment" );
   FC_ASSERT( recovery_commitment_of( op.recovery_key, op.salt ) == a.recovery_commitment,
              "Recovery key and salt do not match the commitment" );
   FC_ASSERT( find_recovery( d, op.account ) == nullptr, "A recovery is already pending" );
   for( const auto* auth : { &op.new_owner, &op.new_active } )
      for( const auto& acc : auth->account_auths )
         FC_ASSERT( d.find( acc.first ) != nullptr, "Unknown account ${a} in a new authority", ("a", acc.first) );
   // BSIP PQ-F section 1.1 from HF-PQ2 (the light profile is possible: the commitment is confirmed)
   pq_check_new_authority( d, op.new_owner, "owner" );
   pq_check_new_active_authority( d, a, op.new_active, op.new_owner );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

object_id_type account_recovery_evaluator::do_apply( const account_recovery_operation& op )
{ try {
   database& d = db();
   const uint32_t delay = pq_min_recovery_delay;
   const auto& obj = d.create<pq_recovery_object>( [&op, &d, delay]( pq_recovery_object& r ) {
      r.account = op.account;
      r.new_owner = op.new_owner;
      r.new_active = op.new_active;
      r.submitted_time = d.head_block_time();
      r.effective_time = d.head_block_time() + delay;
      r.effective_block_num = d.head_block_num() + 1
            + pq_min_blocks_for_delay( delay, d.get_global_properties().parameters.block_interval );
   } );
   return obj.id;
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_contest_evaluator::do_evaluate( const recovery_contest_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   _recovery = find_recovery( d, op.account );
   FC_ASSERT( _recovery != nullptr, "No recovery is pending" );
   FC_ASSERT( pq_owner_is_dual_family( d, op.account( d ) ), "Only a dual-family owner authority can contest" );
   if( op.withdraw_contest )
      FC_ASSERT( _recovery->contested, "The recovery is not contested" );
   else
      FC_ASSERT( !_recovery->contested, "The recovery is contested already" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_contest_evaluator::do_apply( const recovery_contest_operation& op )
{ try {
   database& d = db();
   if( op.withdraw_contest )
      d.complete_pq_recovery( *_recovery, true );   // the owner accepts the recovery
   else
      d.modify( *_recovery, []( pq_recovery_object& r ) { r.contested = true; } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_withdraw_evaluator::do_evaluate( const recovery_withdraw_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   _recovery = find_recovery( d, op.account );
   FC_ASSERT( _recovery != nullptr, "No recovery is pending" );
   FC_ASSERT( recovery_commitment_of( op.recovery_key, op.salt ) == op.account( d ).recovery_commitment,
              "Recovery key and salt do not match the commitment" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_withdraw_evaluator::do_apply( const recovery_withdraw_operation& op )
{ try {
   db().complete_pq_recovery( *_recovery, false );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result pending_change_recovery_evaluator::do_evaluate( const pending_change_recovery_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   FC_ASSERT( find_recovery( d, op.account ) == nullptr, "A recovery of the account is pending" );
   const account_object& a = op.account( d );
   FC_ASSERT( a.has_confirmed_recovery(), "The account has no confirmed recovery commitment" );
   FC_ASSERT( recovery_commitment_of( op.recovery_key, op.salt ) == a.recovery_commitment,
              "Recovery key and salt do not match the commitment" );
   _change = &op.change( d );
   FC_ASSERT( _change->account == op.account, "The pending change belongs to another account" );
   FC_ASSERT( op.cancel || _change->is_owner_change, "Only an owner change can be co-signed" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result pending_change_recovery_evaluator::do_apply( const pending_change_recovery_operation& op )
{ try {
   database& d = db();
   if( op.cancel )
      d.remove( *_change );   // section 8
   else
   {
      // section 2: 48 hours after the submission (halt-safe), unless it is due earlier anyway
      const uint8_t interval = d.get_global_properties().parameters.block_interval;
      d.modify( *_change, [interval]( pending_authority_change_object& c ) {
         c.effective_time = std::min( c.effective_time, c.submitted_time + pq_cosigned_owner_change_delay );
         c.effective_block_num = std::min( c.effective_block_num,
               c.submitted_block + pq_min_blocks_for_delay( pq_cosigned_owner_change_delay, interval ) );
      } );
   }
   d.modify( op.account( d ), []( account_object& a ) {   // section 6: the key is spent
      a.recovery_commitment = pq_recovery_commitment_type();
      a.recovery_confirmed = false;
   } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result sentinel_cancel_evaluator::do_evaluate( const sentinel_cancel_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   FC_ASSERT( op.account( d ).sentinels.count( op.sentinel ) == 1, "Not a sentinel of the account" );
   _change = &op.change( d );
   FC_ASSERT( _change->account == op.account, "The pending change belongs to another account" );
   FC_ASSERT( !_change->op.is_type<account_update_operation>()
              || !_change->op.get<account_update_operation>().extensions.value.sentinels.valid(),
              "A sentinel cannot cancel a change of the sentinels" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result sentinel_cancel_evaluator::do_apply( const sentinel_cancel_operation& )
{ try {
   db().remove( *_change );
   return void_result();
} FC_CAPTURE_AND_RETHROW() }

void_result sentinel_freeze_evaluator::do_evaluate( const sentinel_freeze_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   FC_ASSERT( op.account( d ).sentinels.count( op.sentinel ) == 1, "Not a sentinel of the account" );
   FC_ASSERT( d.find_active_sentinel_freeze( op.account ) == nullptr, "The account is frozen by a sentinel already" );
   const auto& idx = d.get_index_type<pq_sentinel_freeze_index>().indices().get<by_account>();
   uint32_t recent = 0;
   for( auto itr = idx.lower_bound( op.account ); itr != idx.end() && itr->account == op.account; ++itr )
      if( itr->sentinel == op.sentinel && itr->frozen_at + pq_sentinel_freeze_window > d.head_block_time() )
         ++recent;
   FC_ASSERT( recent < pq_max_sentinel_freezes, "The sentinel may freeze the account at most ${n} times in ${w} seconds",
              ("n", pq_max_sentinel_freezes)("w", pq_sentinel_freeze_window) );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

object_id_type sentinel_freeze_evaluator::do_apply( const sentinel_freeze_operation& op )
{ try {
   database& d = db();
   return d.create<pq_sentinel_freeze_object>( [&op, &d]( pq_sentinel_freeze_object& f ) {
      f.account = op.account;
      f.sentinel = op.sentinel;
      f.frozen_at = d.head_block_time();
      f.expires = d.head_block_time() + pq_sentinel_freeze_duration;
   } ).id;
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result sentinel_freeze_confirm_evaluator::do_evaluate( const sentinel_freeze_confirm_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   _freeze = d.find_active_sentinel_freeze( op.account );
   FC_ASSERT( _freeze != nullptr, "The account is not frozen by a sentinel" );
   FC_ASSERT( pq_owner_is_dual_family( d, op.account( d ) ), "Only a dual-family owner authority can do this" );
   if( op.lift )
      FC_ASSERT( _freeze->confirmed, "Only a confirmed freeze can be lifted" );
   else
      FC_ASSERT( !_freeze->confirmed, "The freeze is confirmed already" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result sentinel_freeze_confirm_evaluator::do_apply( const sentinel_freeze_confirm_operation& op )
{ try {
   database& d = db();
   const auto now = d.head_block_time();
   d.modify( *_freeze, [&op, now]( pq_sentinel_freeze_object& f ) {
      f.confirmed = !op.lift;
      if( op.lift )
         f.expires = std::min( f.expires, now );
   } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result dispute_resolve_evaluator::do_evaluate( const dispute_resolve_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   _recovery = find_recovery( d, op.account );
   FC_ASSERT( _recovery != nullptr && _recovery->contested, "The account has no dispute freeze" );
   FC_ASSERT( op.account( d ).guardians.accounts.count( op.guardian ) == 1, "Not a guardian of the account" );
   FC_ASSERT( pq_owner_is_dual_family( d, op.guardian( d ) ), "A guardian needs a dual-family owner authority" );
   const auto itr = _recovery->guardian_votes.find( op.guardian );
   FC_ASSERT( itr == _recovery->guardian_votes.end() || itr->second != op.accept_recovery,
              "The guardian has voted for this outcome already" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result dispute_resolve_evaluator::do_apply( const dispute_resolve_operation& op )
{ try {
   database& d = db();
   d.modify( *_recovery, [&op]( pq_recovery_object& r ) { r.guardian_votes[ op.guardian ] = op.accept_recovery; } );
   const auto& guardians = op.account( d ).guardians;
   uint32_t same = 0;
   for( const auto& v : _recovery->guardian_votes )
      if( v.second == op.accept_recovery && guardians.accounts.count( v.first ) == 1 )
         ++same;
   if( same >= guardians.threshold )
      d.complete_pq_recovery( *_recovery, op.accept_recovery );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

} } // graphene::chain
