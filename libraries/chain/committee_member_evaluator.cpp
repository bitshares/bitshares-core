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
#include <graphene/chain/committee_member_evaluator.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/vote.hpp>
#include <graphene/chain/transaction_evaluation_state.hpp>

namespace graphene { namespace chain {

namespace {

constexpr uint32_t PQ_SECONDS_PER_DAY = 86400u;
constexpr uint32_t PQ_AUTHORITY_DEADLINE_MIN_DELAY = 2u * 365u * PQ_SECONDS_PER_DAY;
constexpr uint32_t PQ_WITNESS_DEADLINE_MIN_DELAY = 182u * PQ_SECONDS_PER_DAY;

const chain_parameters& effective_parameters( const global_property_object& gpo )
{
   return gpo.pending_parameters ? *gpo.pending_parameters : gpo.parameters;
}

template<typename T>
void carry_field_if_omitted( optional<T>& out, const optional<T>& base )
{
   if( !out.valid() && base.valid() )
      out = base;
}

} // namespace

void_result committee_member_create_evaluator::do_evaluate( const committee_member_create_operation& op )
{ try {
   FC_ASSERT(db().get(op.committee_member_account).is_lifetime_member());
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

object_id_type committee_member_create_evaluator::do_apply( const committee_member_create_operation& op )
{ try {
   vote_id_type vote_id;
   db().modify(db().get_global_properties(), [&vote_id](global_property_object& p) {
      vote_id = vote_id_type(vote_id_type::committee, p.next_available_vote_id++);
   });

   const auto& new_del_object = db().create<committee_member_object>( [&]( committee_member_object& obj ){
         obj.committee_member_account   = op.committee_member_account;
         obj.vote_id            = vote_id;
         obj.url                = op.url;
   });
   return new_del_object.id;
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result committee_member_update_evaluator::do_evaluate( const committee_member_update_operation& op )
{ try {
   FC_ASSERT(db().get(op.committee_member).committee_member_account == op.committee_member_account);
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result committee_member_update_evaluator::do_apply( const committee_member_update_operation& op )
{ try {
   database& _db = db();
   _db.modify(
      _db.get(op.committee_member),
      [&]( committee_member_object& com )
      {
         if( op.new_url.valid() )
            com.url = *op.new_url;
      });
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result committee_member_update_global_parameters_evaluator::do_evaluate(
        const committee_member_update_global_parameters_operation& o)
{ try {
   FC_ASSERT(trx_state->_is_proposed_trx);

   database& d = db();
   const global_property_object& gpo = d.get_global_properties();
   const chain_parameters& current_params = effective_parameters(gpo);
   const chain_parameters& proposed = o.new_parameters;

   // -------------------------------------------------------------------------
   // One-way latches. A latch that is already set cannot be cleared, and a
   // replacement proposal must carry it explicitly so a pending latched value
   // cannot be erased before promotion.
   // -------------------------------------------------------------------------
   const bool current_serialization = current_params.get_pq_serialization_active();
   const bool current_emergency = current_params.get_pq_emergency_sunset();
   const bool current_protected = current_params.get_pq_protected_profile_active();

   const bool has_serialization =
      proposed.extensions.value.pq_serialization_active.valid();
   const bool proposed_serialization =
      has_serialization && *proposed.extensions.value.pq_serialization_active;
   if( current_serialization && (!has_serialization || !proposed_serialization) )
   {
      FC_THROW_EXCEPTION( pq_serialization_latch,
         "PQ serialization activation latch is active; omission or explicit "
         "false would clear it. Explicitly set pq_serialization_active=true "
         "to preserve the latch." );
   }

   const bool has_emergency =
      proposed.extensions.value.pq_emergency_sunset.valid();
   const bool proposed_emergency =
      has_emergency && *proposed.extensions.value.pq_emergency_sunset;
   if( current_emergency && (!has_emergency || !proposed_emergency) )
   {
      FC_THROW_EXCEPTION( pq_emergency_sunset_latch,
         "PQ emergency sunset latch is active; omission or explicit false would "
         "clear it. Explicitly set pq_emergency_sunset=true to preserve the latch." );
   }

   const bool has_protected =
      proposed.extensions.value.pq_protected_profile_active.valid();
   const bool proposed_protected =
      has_protected && *proposed.extensions.value.pq_protected_profile_active;
   if( current_protected && (!has_protected || !proposed_protected) )
   {
      FC_THROW_EXCEPTION( fc::exception,
         "PQ protected profile latch is active; omission or explicit false would "
         "clear it. Explicitly set pq_protected_profile_active=true to preserve it." );
   }

   // -------------------------------------------------------------------------
   // S1: Stealth activation latch (one-way).
   // -------------------------------------------------------------------------
   const bool current_stealth = current_params.get_stealth_active();

   const bool has_stealth =
      proposed.extensions.value.stealth_active.valid();
   const bool proposed_stealth =
      has_stealth && *proposed.extensions.value.stealth_active;

   if( current_stealth && (!has_stealth || !proposed_stealth) )
   {
      FC_THROW_EXCEPTION( stealth_activation_latch,
         "Stealth activation latch is active; omission or explicit false "
         "would clear it. Explicitly set stealth_active=true to preserve the latch." );
   }

   // Setting stealth_active=true requires all preconditions:
   // 1. PQ serialization already active
   // 2. Compile-time floor HARDFORK_STEALTH_TIME passed
   // 3. PQ_DISABLE_CONFIDENTIAL_BIT (0x40) NOT set in disabled_pq_schemes
   // 4. Fee entries exist for all five active stealth ops
   const uint32_t current_disabled = current_params.get_disabled_pq_schemes();
   const uint32_t proposed_disabled =
      proposed.extensions.value.disabled_pq_schemes.valid() ?
         *proposed.extensions.value.disabled_pq_schemes : current_disabled;
   const uint32_t PQ_DISABLE_CONFIDENTIAL_BIT = 0x40u;

   if( !current_stealth && proposed_stealth )
   {
      if( !current_params.get_pq_serialization_active() )
      {
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: PQ serialization is not active" );
      }
      if( !HARDFORK_STEALTH_PASSED( d.head_block_time() ) )
      {
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: HARDFORK_STEALTH_TIME not yet reached" );
      }
      if( proposed_disabled & PQ_DISABLE_CONFIDENTIAL_BIT )
      {
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: PQ_DISABLE_CONFIDENTIAL_BIT (BSIP-141 exit "
            "window) is set; stealth and BSIP-141 ladder are mutually exclusive" );
      }
      // Check fee entries for the five active stealth ops (112-116)
      const fee_schedule& fee_schedule = current_params.get_current_fees();
      if( !fee_schedule.exists<stealth_transfer_operation>() )
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: missing fee entry for stealth_transfer_operation (tag 112)" );
      if( !fee_schedule.exists<freeze_blind_operation>() )
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: missing fee entry for freeze_blind_operation (tag 113)" );
      if( !fee_schedule.exists<turnstile_reproof_operation>() )
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: missing fee entry for turnstile_reproof_operation (tag 114)" );
      if( !fee_schedule.exists<parity_review_operation>() )
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: missing fee entry for parity_review_operation (tag 115)" );
      if( !fee_schedule.exists<stealth_explicit_spend_operation>() )
         FC_THROW_EXCEPTION( stealth_activation_latch,
            "Cannot activate stealth: missing fee entry for stealth_explicit_spend_operation (tag 116)" );
   }

   // Symmetric exclusion: reject any proposal newly setting
   // PQ_DISABLE_CONFIDENTIAL_BIT while stealth_active is true.
   const bool setting_confidential_disable =
      (proposed_disabled & PQ_DISABLE_CONFIDENTIAL_BIT) &&
      !(current_disabled & PQ_DISABLE_CONFIDENTIAL_BIT);
   if( current_stealth && setting_confidential_disable )
   {
      FC_THROW_EXCEPTION( stealth_activation_latch,
         "Cannot set PQ_DISABLE_CONFIDENTIAL_BIT while stealth_active is true; "
         "stealth and BSIP-141 ladder are mutually exclusive" );
   }

   // The activation block number is stamped by the chain at promotion and is
   // immutable. A committee proposal may echo the recorded value but cannot
   // set, change, or clear it.
   const uint32_t current_activation_block = current_params.get_pq_activation_block_num();
   if( proposed.extensions.value.pq_activation_block_num.valid() &&
       *proposed.extensions.value.pq_activation_block_num != current_activation_block )
   {
      FC_THROW_EXCEPTION( fc::exception,
         "pq_activation_block_num cannot be set, changed, or cleared by committee proposal" );
   }

   // The confidential-disabled timestamp is stamped once by the chain and is
   // then immutable.
   const uint32_t current_confidential_time =
      current_params.get_pq_confidential_disabled_time();
   if( proposed.extensions.value.pq_confidential_disabled_time.valid() &&
       *proposed.extensions.value.pq_confidential_disabled_time != current_confidential_time )
   {
      FC_THROW_EXCEPTION( fc::exception,
         "pq_confidential_disabled_time is stamped by the chain and cannot be changed by committee proposal" );
   }

   // -------------------------------------------------------------------------
   // Crypto-agility scheme mask. Tag 0 (ML-DSA-87) is the approved value-bearing
   // scheme and can never be disabled. Bits 0-3 are scheme tags; bit 0x40 is the
   // separate confidential-operation feature bit; unknown bits are rejected.
   // The mask is monotonic: previously disabled schemes cannot be re-enabled.
   // -------------------------------------------------------------------------
   uint32_t final_disabled = current_disabled;
   if( proposed.extensions.value.disabled_pq_schemes.valid() )
      final_disabled = *proposed.extensions.value.disabled_pq_schemes;

   if( (final_disabled & ~chain_parameters::PQ_VALID_DISABLED_MASK) != 0 )
   {
      FC_THROW_EXCEPTION( fc::exception,
         "disabled_pq_schemes contains unknown bits" );
   }
   const uint32_t cumulative = final_disabled | current_disabled;
   if( (cumulative & chain_parameters::PQ_APPROVED_SCHEME_MASK) != 0 )
   {
      FC_THROW_EXCEPTION( pq_all_schemes_disabled,
         "Cannot disable the approved ML-DSA-87 PQ signature scheme (tag 0)" );
   }
   if( (final_disabled & current_disabled) != current_disabled )
   {
      FC_THROW_EXCEPTION( fc::exception,
         "disabled_pq_schemes is monotonic; previously disabled schemes cannot be re-enabled" );
   }

   // BSIP-148 Invariant 4: before disabling a PQ scheme, verify no active
   // account has an authority whose only PQ keys are of the scheme being
   // disabled. The scan is bounded to prevent chain-halting DoS.
   const uint32_t newly_disabled = final_disabled & ~current_disabled;
   if( ( newly_disabled & chain_parameters::PQ_VALID_SCHEME_MASK ) != 0 )
   {
      const auto& account_idx = d.get_index_type< account_index >();
      constexpr uint32_t PQ_STRAND_FUNDS_SCAN_MAX_ACCOUNTS = 100000;
      uint32_t scanned_accounts = 0;
      for( const auto& acnt : account_idx.indices() )
      {
         if( ++scanned_accounts > PQ_STRAND_FUNDS_SCAN_MAX_ACCOUNTS )
         {
            FC_THROW_EXCEPTION( fc::exception,
               "PQ scheme disable strand-funds scan exceeded ${n} accounts; "
               "manual review required before disabling scheme",
               ("n", PQ_STRAND_FUNDS_SCAN_MAX_ACCOUNTS) );
         }
         const authority* authorities[2] = { &acnt.owner, &acnt.active };
         for( const authority* auth : authorities )
         {
            if( auth->pq_key_auths.value.empty() )
               continue;
            bool only_disabled_pq_keys = true;
            for( const auto& ka : auth->pq_key_auths.value )
            {
               const uint8_t tag = ka.first.which();
               if( tag >= 32 || !( newly_disabled & (1u << tag) ) )
               {
                  only_disabled_pq_keys = false;
                  break;
               }
            }
            if( only_disabled_pq_keys && auth->weight_threshold > 0 )
            {
               FC_THROW_EXCEPTION( pq_scheme_disable_would_strand_funds,
                  "Disabling PQ scheme would strand funds for account " +
                  std::to_string(acnt.id.number) +
                  " - all its PQ keys are of the disabled scheme" );
            }
         }
      }
   }

   // -------------------------------------------------------------------------
   // Migration-ladder deadlines.
   // -------------------------------------------------------------------------
   const uint32_t now = d.head_block_time().sec_since_epoch();
   const uint32_t activation_anchor =
      gpo.pq_activation_time != 0 ? gpo.pq_activation_time : now;
   const uint32_t maintenance_interval =
      proposed.maintenance_interval != 0 ? proposed.maintenance_interval
                                         : current_params.maintenance_interval;

   const uint32_t current_deadline = current_params.get_pq_authority_deadline();
   const bool has_deadline = proposed.extensions.value.pq_authority_deadline.valid();
   const uint32_t proposed_deadline = has_deadline
      ? *proposed.extensions.value.pq_authority_deadline
      : current_deadline;

   // Emergency sunset requires an explicit, nonzero, bounded deadline in the
   // proposal that sets the latch.
   const bool setting_emergency = !current_emergency && proposed_emergency;
   if( setting_emergency )
   {
      if( !has_deadline || proposed_deadline == 0 )
      {
         FC_THROW_EXCEPTION( pq_emergency_sunset_latch,
            "PQ emergency sunset requires an explicit pq_authority_deadline > 0" );
      }
   }

   const bool final_emergency = current_emergency || proposed_emergency;
   const bool sunset_reached = current_deadline != 0 && now >= current_deadline;

   // After sunset or under an active emergency sunset, deadline can never be
   // cleared or extended.
   if( (final_emergency || sunset_reached) && has_deadline )
   {
      if( proposed_deadline == 0 ||
          (current_deadline != 0 && proposed_deadline > current_deadline) )
      {
         FC_THROW_EXCEPTION( pq_ecdsa_reenable_prohibited,
            "Cannot extend or clear the PQ authority deadline after sunset or "
            "under emergency sunset; ECDSA-only authorities must not be re-enabled" );
      }
   }

   if( setting_emergency )
   {
      if( proposed_deadline <= now )
      {
         FC_THROW_EXCEPTION( fc::exception,
            "pq_authority_deadline must be in the future when setting emergency sunset" );
      }
      // Emergency sunset compresses the sunset to at most the next maintenance
      // interval. An unbounded deadline would defeat the emergency path.
      if( proposed_deadline > now + maintenance_interval )
      {
         FC_THROW_EXCEPTION( fc::exception,
            "pq_authority_deadline under emergency sunset must be bounded by the next maintenance interval" );
      }
   }
   else if( has_deadline && proposed_deadline != current_deadline )
   {
      if( proposed_deadline != 0 )
      {
         if( proposed_deadline <= now )
         {
            FC_THROW_EXCEPTION( fc::exception,
               "pq_authority_deadline must be in the future" );
         }
         if( final_emergency )
         {
            // Shortening an active emergency deadline is allowed; it remains
            // bounded by the original emergency deadline.
         }
         else
         {
            // Normal sunset deadline must be no earlier than PQ activation + 2 years.
            const uint32_t minimum_deadline =
               activation_anchor + PQ_AUTHORITY_DEADLINE_MIN_DELAY;
            if( proposed_deadline < minimum_deadline )
            {
               FC_THROW_EXCEPTION( fc::exception,
                  "pq_authority_deadline must be no earlier than PQ activation plus two years" );
            }
         }
      }
   }

   const uint32_t current_witness_deadline = current_params.get_pq_witness_deadline();
   if( proposed.extensions.value.pq_witness_deadline.valid() )
   {
      const uint32_t proposed_witness_deadline =
         *proposed.extensions.value.pq_witness_deadline;
      if( proposed_witness_deadline == 0 )
      {
         FC_THROW_EXCEPTION( fc::exception,
            "pq_witness_deadline must be nonzero when present" );
      }
      if( proposed_witness_deadline != current_witness_deadline )
      {
         if( proposed_witness_deadline <= now )
         {
            FC_THROW_EXCEPTION( fc::exception,
               "pq_witness_deadline must be in the future" );
         }
         const uint32_t minimum_witness_deadline =
            activation_anchor + PQ_WITNESS_DEADLINE_MIN_DELAY;
         if( proposed_witness_deadline < minimum_witness_deadline )
         {
            FC_THROW_EXCEPTION( fc::exception,
               "pq_witness_deadline must be no earlier than PQ activation plus six months" );
         }
      }
   }

   // -------------------------------------------------------------------------
   // Protected-profile exit-window floor. While the protected profile is
   // active the confidential exit window cannot be lowered.
   // -------------------------------------------------------------------------
   const bool final_protected = current_protected || proposed_protected;
   if( final_protected && proposed.extensions.value.pq_exit_window_seconds.valid() )
   {
      const uint32_t current_exit_window = current_params.get_pq_exit_window_seconds();
      if( *proposed.extensions.value.pq_exit_window_seconds < current_exit_window )
      {
         FC_THROW_EXCEPTION( fc::exception,
            "pq_exit_window_seconds cannot be lowered while the protected profile is active" );
      }
   }

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result committee_member_update_global_parameters_evaluator::do_apply(
        const committee_member_update_global_parameters_operation& o)
{ try {
   database& d = db();
   const chain_parameters current = effective_parameters(d.get_global_properties());
   const uint32_t now = d.head_block_time().sec_since_epoch();

   const uint32_t current_activation_block = current.get_pq_activation_block_num();
   const uint32_t current_confidential_time = current.get_pq_confidential_disabled_time();
   const uint32_t current_disabled = current.get_disabled_pq_schemes();

   d.modify(d.get_global_properties(), [&]( global_property_object& p )
   {
      chain_parameters updated = o.new_parameters;

      // Omitted PQ fields carry forward from the effective current state so a
      // replacement proposal cannot silently clear a safeguard.
      carry_field_if_omitted( updated.extensions.value.pq_serialization_active,
                              current.extensions.value.pq_serialization_active );
      carry_field_if_omitted( updated.extensions.value.pq_emergency_sunset,
                              current.extensions.value.pq_emergency_sunset );
      carry_field_if_omitted( updated.extensions.value.disabled_pq_schemes,
                              current.extensions.value.disabled_pq_schemes );
      carry_field_if_omitted( updated.extensions.value.pq_authority_deadline,
                              current.extensions.value.pq_authority_deadline );
      carry_field_if_omitted( updated.extensions.value.pq_witness_deadline,
                              current.extensions.value.pq_witness_deadline );
      carry_field_if_omitted( updated.extensions.value.pq_protected_profile_active,
                              current.extensions.value.pq_protected_profile_active );
      carry_field_if_omitted( updated.extensions.value.pq_migration_percent,
                              current.extensions.value.pq_migration_percent );
      carry_field_if_omitted( updated.extensions.value.pq_exit_window_seconds,
                              current.extensions.value.pq_exit_window_seconds );
      carry_field_if_omitted( updated.extensions.value.pq_activation_block_num,
                              current.extensions.value.pq_activation_block_num );
      carry_field_if_omitted( updated.extensions.value.pq_confidential_disabled_time,
                              current.extensions.value.pq_confidential_disabled_time );
      carry_field_if_omitted( updated.extensions.value.stealth_active,
                              current.extensions.value.stealth_active );

      // Latches are one-way regardless of proposal content.
      if( current.get_pq_serialization_active() )
         updated.extensions.value.pq_serialization_active = true;
      if( current.get_pq_emergency_sunset() )
         updated.extensions.value.pq_emergency_sunset = true;
      if( current.get_pq_protected_profile_active() )
         updated.extensions.value.pq_protected_profile_active = true;
      if( current.get_stealth_active() )
         updated.extensions.value.stealth_active = true;

      // Scheme mask is monotonic and cumulative.
      const uint32_t proposed_disabled =
         updated.extensions.value.disabled_pq_schemes.valid()
            ? *updated.extensions.value.disabled_pq_schemes
            : current_disabled;
      const uint32_t merged_disabled = proposed_disabled | current_disabled;
      if( merged_disabled != 0 ||
          current.extensions.value.disabled_pq_schemes.valid() ||
          updated.extensions.value.disabled_pq_schemes.valid() )
      {
         updated.extensions.value.disabled_pq_schemes = merged_disabled;
      }

      // Recorded activation height is immutable.
      if( current_activation_block != 0 )
         updated.extensions.value.pq_activation_block_num = current_activation_block;

      // The confidential-disabled vote timestamp is one-way and chain-stamped.
      if( current_confidential_time != 0 )
      {
         updated.extensions.value.pq_confidential_disabled_time =
            current_confidential_time;
      }
      else
      {
         const bool newly_disabled =
            (merged_disabled & chain_parameters::PQ_DISABLE_CONFIDENTIAL_BIT) &&
            !(current_disabled & chain_parameters::PQ_DISABLE_CONFIDENTIAL_BIT);
         if( newly_disabled )
            updated.extensions.value.pq_confidential_disabled_time = now;
      }

      p.pending_parameters = updated;
   });

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

} } // graphene::chain

void_result committee_member_emergency_sunset_evaluator::do_evaluate(
      const committee_member_emergency_sunset_operation& o)
{ try {
   FC_ASSERT( trx_state->_is_proposed_trx );

   database& d = db();
   const global_property_object& gpo = d.get_global_properties();
   const chain_parameters& current_params = effective_parameters(gpo);

   // Must be a proposed transaction
   FC_ASSERT( trx_state->_is_proposed_trx );

   // Verify the new sunset block is in the future
   const uint32_t now = d.head_block_num();
   FC_ASSERT( o.new_sunset_block > now, "Emergency sunset block must be in the future" );

   // Emergency sunset can only compress the deadline, not extend it
   const uint32_t current_deadline = current_params.get_pq_authority_deadline();
   if( current_deadline != 0 )
   {
      FC_ASSERT( o.new_sunset_block < current_deadline,
                 "Emergency sunset can only accelerate, not extend the deadline" );
   }

   // Require 2/3 committee supermajority - checked at proposal evaluation time
   // by the proposal system (proposal must have enough committee approvals)

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result committee_member_emergency_sunset_evaluator::do_apply(
      const committee_member_emergency_sunset_operation& o)
{ try {
   database& d = db();
   const uint32_t now = d.head_block_time().sec_since_epoch();

   d.modify( d.get_global_properties(), [&]( global_property_object& p )
   {
      chain_parameters updated = effective_parameters(p);
      updated.extensions.value.pq_emergency_sunset = true;
      updated.extensions.value.pq_authority_deadline = o.new_sunset_block;
      p.pending_parameters = updated;
   });

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

} } // graphene::chain
