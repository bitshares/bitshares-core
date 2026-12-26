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
#include <graphene/chain/database.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/vote.hpp>
#include <graphene/chain/transaction_evaluation_state.hpp>

namespace graphene { namespace chain {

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

   // BTS-PQ-1: PQ serialization latch is one-way; cannot be cleared
   const auto& current_params = db().get_global_properties().parameters;
   if( current_params.get_pq_serialization_active() )
   {
      if( o.new_parameters.extensions.value.pq_serialization_active.valid() &&
          !*o.new_parameters.extensions.value.pq_serialization_active )
      {
         FC_THROW_EXCEPTION( pq_serialization_latch, "PQ serialization latch cannot be cleared" );
      }
   }
   // BLOCKER-2: If current latch is set and proposal omits the field (or sets it to false),
   // treat omission as an attempt to clear it. This prevents silent clearing.
   else if( current_params.get_pq_serialization_active() &&
            !o.new_parameters.extensions.value.pq_serialization_active.valid() )
   {
      FC_THROW_EXCEPTION( pq_serialization_latch,
         "PQ serialization latch is active; omission in proposal would clear it. "
         "Explicitly set pq_serialization_active=true to preserve the latch." );
   }

   // BTS-PQ-1: PQ emergency sunset latch is one-way; cannot be cleared
   if( current_params.get_pq_emergency_sunset() )
   {
      if( o.new_parameters.extensions.value.pq_emergency_sunset.valid() &&
          !*o.new_parameters.extensions.value.pq_emergency_sunset )
      {
         FC_THROW_EXCEPTION( pq_emergency_sunset_latch, "PQ emergency sunset latch cannot be cleared" );
      }
   }
   // BLOCKER-2: omission check
   else if( current_params.get_pq_emergency_sunset() &&
            !o.new_parameters.extensions.value.pq_emergency_sunset.valid() )
   {
      FC_THROW_EXCEPTION( pq_emergency_sunset_latch,
         "PQ emergency sunset latch is active; omission in proposal would clear it. "
         "Explicitly set pq_emergency_sunset=true to preserve the latch." );
   }

   // BTS-PQ-1: PQ serialization cannot be activated before the hard fork
   // time floor. The latch is one-way, so once set it cannot be cleared.
   // pq_serialization_active cannot be cleared by omission or explicit false.
   if( current_params.get_pq_serialization_active() &&
       ( !o.new_parameters.extensions.value.pq_serialization_active.valid() ||
         !*o.new_parameters.extensions.value.pq_serialization_active ) )
   {
      FC_THROW_EXCEPTION( pq_serialization_latch,
         "PQ serialization activation latch is active; omission or explicit "
         "false would clear it. Explicitly set pq_serialization_active=true "
         "to preserve the latch." );
   }
   // Governance may set the latch before the hard fork time floor; activation
   // (is_pq_serialization_active returning true) only happens at or after the
   // floor via HARDFORK_BTS_PQ_1_PASSED() in db_block.cpp.

   // BTS-PQ-1: Cannot disable all PQ signature schemes - at least one must remain enabled.
   // Evaluate the cumulative state, not just the proposed value: a proposal that
   // disables the last remaining family after earlier votes must be rejected too.
   if( o.new_parameters.extensions.value.disabled_pq_schemes.valid() )
   {
      uint32_t proposed = *o.new_parameters.extensions.value.disabled_pq_schemes;
      uint32_t cumulative = current_params.get_disabled_pq_schemes() | proposed;
      uint32_t all_pq_schemes = 0x0F;
      if( (cumulative & all_pq_schemes) == all_pq_schemes )
      {
         FC_THROW_EXCEPTION( pq_all_schemes_disabled, "Cannot disable all PQ signature schemes - at least one must remain enabled" );
      }

      // BTS-PQ-1 BSIP-148 Invariant 4: before disabling a PQ scheme, verify no
      // active account has an authority where the only PQ keys are of the scheme
      // being disabled. If such accounts exist, the update strands their funds.
      uint32_t newly_disabled = proposed & ~current_params.get_disabled_pq_schemes();
      if( newly_disabled != 0 )
      {
         const auto& account_idx = db().get_index_type<account_index>();
         // AR9-010: Bound the strand-funds account scan to prevent chain-halting DoS.
         // Without a cap, a proposal disabling a PQ scheme on a chain with millions
         // of accounts would iterate every account, blocking block production.
         // This scan only runs when a PQ scheme is being disabled (rare governance
         // event), so a bounded scan is acceptable: if the limit is reached, the
         // proposal is rejected and manual review is required.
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
            // Check both owner and active authorities. GLM F13: the strand-funds
            // scan previously only checked active, leaving owner-only PQ keys
            // stranded when their scheme was disabled.
            for( const auto& auth : { acnt.owner, acnt.active } )
            {
               if( auth.pq_key_auths.value.empty() )
                  continue;
               bool only_disabled_pq_keys = true;
               for( const auto& ka : auth.pq_key_auths.value )
               {
                  uint8_t tag = ka.first.which();
                  if( !( newly_disabled & (1u << tag) ) )
                  {
                     only_disabled_pq_keys = false;
                     break;
                  }
               }
               if( only_disabled_pq_keys && auth.weight_threshold > 0 )
               {
                  FC_THROW_EXCEPTION( pq_scheme_disable_would_strand_funds,
                     "Disabling PQ scheme would strand funds for account " + std::to_string(acnt.id.number) + " - all its PQ keys are of the disabled scheme" );
               }
            }
         }
      }
   }

   // BTS-PQ-1 Spec 10.3 item 2: after sunset T, no parameter change may re-enable
   // an authority satisfiable by ECDSA alone. Extending or clearing the authority
   // deadline after sunset is the parameter path that would re-enable it.
   {
      const uint32_t current_deadline = current_params.get_pq_sunset_deadline();
      const bool emergency_sunset = current_params.get_pq_emergency_sunset();
      const bool sunset_reached = (current_deadline != 0 &&
         db().head_block_time().sec_since_epoch() >= current_deadline) ||
         emergency_sunset;

      if( sunset_reached &&
          o.new_parameters.extensions.value.pq_authority_deadline.valid() )
      {
         const uint32_t proposed_deadline =
            *o.new_parameters.extensions.value.pq_authority_deadline;
         if( proposed_deadline == 0 || proposed_deadline > current_deadline )
            FC_THROW_EXCEPTION( pq_ecdsa_reenable_prohibited,
               "Cannot extend or clear the PQ authority deadline after sunset; "
               "ECDSA-only authorities must not be re-enabled" );
      }
      // BLOCKER-2: omission check - pq_authority_deadline already set, proposal omits it
      else if( current_params.get_pq_authority_deadline() != 0 &&
               !o.new_parameters.extensions.value.pq_authority_deadline.valid() )
      {
         FC_THROW_EXCEPTION( pq_ecdsa_reenable_prohibited,
            "PQ authority deadline is set; omission in proposal would clear it. "
            "Explicitly set pq_authority_deadline to preserve it." );
      }
   }

   // BTS-PQ-1: Emergency sunset must carry a deadline. Setting
   // pq_emergency_sunset=true without a pq_authority_deadline leaves the
   // effective deadline at 0; db_block.cpp's sunset_reached never becomes
   // true and legacy-only signatures remain accepted forever (infinite
   // grace). Require a deadline (> 0) either in this proposal or already
   // recorded in current parameters.
   if( o.new_parameters.extensions.value.pq_emergency_sunset.valid() &&
       *o.new_parameters.extensions.value.pq_emergency_sunset )
   {
      uint32_t effective_deadline = 0;
      if( o.new_parameters.extensions.value.pq_authority_deadline.valid() )
         effective_deadline = *o.new_parameters.extensions.value.pq_authority_deadline;
      else
         effective_deadline = current_params.get_pq_authority_deadline();
      if( effective_deadline == 0 )
         FC_THROW_EXCEPTION( pq_emergency_sunset_latch,
            "PQ emergency sunset requires pq_authority_deadline > 0; "
            "without a deadline, sunset_reached never becomes true and "
            "legacy-only signatures remain accepted indefinitely" );
   }

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result committee_member_update_global_parameters_evaluator::do_apply(
        const committee_member_update_global_parameters_operation& o)
{ try {
   // R2-HF-02: Reject proposals attempting to set pq_activation_block_num.
   // The activation height is set by the chain itself at promotion time and is immutable.
   if( o.new_parameters.extensions.value.pq_activation_block_num.valid() )
   {
      FC_THROW_EXCEPTION( fc::exception,
         "pq_activation_block_num cannot be set by committee proposal; it is set by the chain at PQ promotion" );
   }

   database& d = db();
   d.modify(d.get_global_properties(), [&o,&d](global_property_object& p) {
      // The activation height is a one-way latch recorded at promotion. A later
      // parameter proposal carries a fresh chain_parameters value that does not
      // include it, so copy the recorded height forward or a post-activation
      // proposal would reset it to zero and reclassify current blocks as
      // legacy.
      chain_parameters updated = o.new_parameters;
      if( updated.get_pq_activation_block_num() == 0 )
         updated.extensions.value.pq_activation_block_num =
            p.parameters.extensions.value.pq_activation_block_num;

      // When PQ serialization is being activated for the first time via
      // governance, record the activation block height so that
      // serialization_format_for_block() can correctly serve historical
      // blocks in their original format. Without this, blocks produced
      // between governance activation and the maintenance stamp would be
      // served in the wrong wire format.
      if( !p.parameters.get_pq_serialization_active() &&
          updated.extensions.value.pq_serialization_active.valid() &&
          *updated.extensions.value.pq_serialization_active )
      {
         updated.extensions.value.pq_activation_block_num = d.head_block_num() + 1;
      }

      // R4-PM-07: Record the chain time when disable_confidential is first voted in.
      // The BSIP-141 exit window is computed from this recorded vote time (+ pq_exit_window_seconds),
      // not from the compile-time hardfork constant.
      const uint32_t current_disabled = p.parameters.get_disabled_pq_schemes();
      uint32_t proposed_disabled = 0;
      if( updated.extensions.value.disabled_pq_schemes.valid() )
         proposed_disabled = *updated.extensions.value.disabled_pq_schemes;
      const uint32_t disable_confidential_bit = 0x40u;
      const bool newly_disabled = (proposed_disabled & disable_confidential_bit) &&
                                  !(current_disabled & disable_confidential_bit);
      if( newly_disabled && !updated.extensions.value.pq_confidential_disabled_time.valid() )
         updated.extensions.value.pq_confidential_disabled_time =
            d.head_block_time().sec_since_epoch();

      p.pending_parameters = updated;
   });

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

} } // graphene::chain
