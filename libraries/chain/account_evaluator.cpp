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

#include <graphene/chain/account_evaluator.hpp>
#include <graphene/chain/buyback.hpp>
#include <graphene/chain/buyback_object.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/internal_exceptions.hpp>
#include <graphene/chain/registry_object.hpp>
#include <graphene/chain/special_authority_evaluation.hpp>
#include <graphene/chain/special_authority_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/worker_object.hpp>

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace graphene { namespace chain {

void verify_authority_accounts( const database& db, const authority& a )
{
   const auto& chain_params = db.get_global_properties().parameters;
   GRAPHENE_ASSERT(
      a.num_auths() <= chain_params.maximum_authority_membership,
      internal_verify_auth_max_auth_exceeded,
      "Maximum authority membership exceeded" );
   for( const auto& acnt : a.account_auths )
   {
      GRAPHENE_ASSERT( db.find( acnt.first ) != nullptr,
         internal_verify_auth_account_not_found,
         "Account ${a} specified in authority does not exist",
         ("a", acnt.first) );
   }
}

void verify_account_votes( const database& db, const account_options& options )
{
   // ensure account's votes satisfy requirements
   // NB only the part of vote checking that requires chain state is here,
   // the rest occurs in account_options::validate()

   const auto& gpo = db.get_global_properties();
   const auto& chain_params = gpo.parameters;

   FC_ASSERT( options.num_witness <= chain_params.maximum_witness_count,
              "Voted for more witnesses than currently allowed (${c})", ("c", chain_params.maximum_witness_count) );
   FC_ASSERT( options.num_committee <= chain_params.maximum_committee_count,
              "Voted for more committee members than currently allowed (${c})", ("c", chain_params.maximum_committee_count) );

   FC_ASSERT( db.find(options.voting_account), "Invalid proxy account specified." );

   uint32_t max_vote_id = gpo.next_available_vote_id;
   bool has_worker_votes = false;
   for( auto id : options.votes )
   {
      FC_ASSERT( id < max_vote_id, "Can not vote for ${id} which does not exist.", ("id",id) );
      if( id.type() == vote_id_type::worker )
         has_worker_votes = true;
   }

   if( has_worker_votes && (db.head_block_time() >= HARDFORK_607_TIME) )
   {
      const auto& against_worker_idx = db.get_index_type<worker_index>().indices().get<by_vote_against>();
      for( auto id : options.votes )
      {
         if( id.type() == vote_id_type::worker )
         {
            FC_ASSERT( against_worker_idx.find( id ) == against_worker_idx.end(),
                       "Can no longer vote against a worker." );
         }
      }
   }
   if ( db.head_block_time() >= HARDFORK_CORE_143_TIME ) {
      const auto& approve_worker_idx = db.get_index_type<worker_index>().indices().get<by_vote_for>();
      const auto& committee_idx = db.get_index_type<committee_member_index>().indices().get<by_vote_id>();
      const auto& witness_idx = db.get_index_type<witness_index>().indices().get<by_vote_id>();
      for ( auto id : options.votes ) {
         switch ( id.type() ) {
            case vote_id_type::committee:
               FC_ASSERT( committee_idx.find(id) != committee_idx.end(),
                          "Can not vote for ${id} which does not exist.", ("id",id) );
               break;
            case vote_id_type::witness:
               FC_ASSERT( witness_idx.find(id) != witness_idx.end(),
                          "Can not vote for ${id} which does not exist.", ("id",id) );
               break;
            case vote_id_type::worker:
               FC_ASSERT( approve_worker_idx.find( id ) != approve_worker_idx.end(),
                          "Can not vote for ${id} which does not exist.", ("id",id) );
               break;
            default:
               FC_THROW( "Invalid Vote Type: ${id}", ("id", id) );
               break;
         }
      }
   }
}

void_result account_create_evaluator::do_evaluate( const account_create_operation& op )
{ try {
   database& d = db();

   FC_ASSERT( fee_paying_account->is_lifetime_member(), "Only Lifetime members may register an account." );
   FC_ASSERT( op.referrer(d).is_member(d.head_block_time()), "The referrer must be either a lifetime or annual subscriber." );

   try
   {
      verify_authority_accounts( d, op.owner );
      verify_authority_accounts( d, op.active );
   }
   GRAPHENE_RECODE_EXC( internal_verify_auth_max_auth_exceeded, account_create_max_auth_exceeded )
   GRAPHENE_RECODE_EXC( internal_verify_auth_account_not_found, account_create_auth_account_not_found )

   if( op.extensions.value.owner_special_authority.valid() )
      evaluate_special_authority( d, *op.extensions.value.owner_special_authority );
   if( op.extensions.value.active_special_authority.valid() )
      evaluate_special_authority( d, *op.extensions.value.active_special_authority );
   if( op.extensions.value.buyback_options.valid() )
      evaluate_buyback_account_options( d, *op.extensions.value.buyback_options );
   verify_account_votes( d, op.options );

   auto& acnt_indx = d.get_index_type<account_index>();
   if( op.name.size() )
   {
      auto current_account_itr = acnt_indx.indices().get<by_name>().find( op.name );
      FC_ASSERT( current_account_itr == acnt_indx.indices().get<by_name>().end(),
                 "Account '${a}' already exists.", ("a",op.name) );
   }

   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

object_id_type account_create_evaluator::do_apply( const account_create_operation& o )
{ try {

   database& d = db();
   uint16_t referrer_percent = o.referrer_percent;
   bool has_small_percent = (
         (db().head_block_time() <= HARDFORK_453_TIME)
      && (o.referrer != o.registrar  )
      && (o.referrer_percent != 0    )
      && (o.referrer_percent <= 0x100)
      );

   if( has_small_percent )
   {
      if( referrer_percent >= 100 )
      {
         wlog( "between 100% and 0x100%:  ${o}", ("o", o) );
      }
      referrer_percent = referrer_percent*100;
      if( referrer_percent > GRAPHENE_100_PERCENT )
         referrer_percent = GRAPHENE_100_PERCENT;
   }

   const auto& global_properties = d.get_global_properties();

   const auto& new_acnt_object = d.create<account_object>( [&o,&d,&global_properties,referrer_percent]
                                                           ( account_object& obj )
   {
         obj.registrar = o.registrar;
         obj.referrer = o.referrer;
         obj.lifetime_referrer = o.referrer(d).lifetime_referrer;

         const auto& params = global_properties.parameters;
         obj.network_fee_percentage = params.network_percent_of_fee;
         obj.lifetime_referrer_fee_percentage = params.lifetime_referrer_percent_of_fee;
         obj.referrer_rewards_percentage = referrer_percent;

         obj.name             = o.name;
         obj.owner            = o.owner;
         obj.active           = o.active;
         obj.options          = o.options;
         obj.num_committee_voted = o.options.num_committee_voted();
         obj.statistics = d.create<account_statistics_object>([&obj](account_statistics_object& s){
                             s.owner = obj.id;
                             s.name = obj.name;
                             s.is_voting = obj.options.is_voting();
                          }).id;

         if( o.extensions.value.owner_special_authority.valid() )
            obj.owner_special_authority = *(o.extensions.value.owner_special_authority);
         if( o.extensions.value.active_special_authority.valid() )
            obj.active_special_authority = *(o.extensions.value.active_special_authority);
         if( o.extensions.value.buyback_options.valid() )
         {
            obj.allowed_assets = o.extensions.value.buyback_options->markets;
            obj.allowed_assets->emplace( o.extensions.value.buyback_options->asset_to_buy );
         }

         obj.creation_block_num = d._current_block_num;
         obj.creation_time      = d._current_block_time;
   });

   const auto& dynamic_properties = d.get_dynamic_global_properties();
   d.modify(dynamic_properties, [](dynamic_global_property_object& p) {
      ++p.accounts_registered_this_interval;
   });

   if( dynamic_properties.accounts_registered_this_interval % global_properties.parameters.accounts_per_fee_scale == 0
         && global_properties.parameters.account_fee_scale_bitshifts != 0 )
   {
      d.modify(global_properties, [](global_property_object& p) {
         p.parameters.get_mutable_fees().get<account_create_operation>().basic_fee <<= p.parameters.account_fee_scale_bitshifts;
      });
   }

   if(    o.extensions.value.owner_special_authority.valid()
       || o.extensions.value.active_special_authority.valid() )
   {
      db().create< special_authority_object >( [&]( special_authority_object& sa )
      {
         sa.account = new_acnt_object.id;
      } );
   }

   if( o.extensions.value.buyback_options.valid() )
   {
      asset_id_type asset_to_buy = o.extensions.value.buyback_options->asset_to_buy;

      d.create< buyback_object >( [&]( buyback_object& bo )
      {
         bo.asset_to_buy = asset_to_buy;
      } );

      d.modify( asset_to_buy(d), [&]( asset_object& a )
      {
         a.buyback_account = new_acnt_object.id;
      } );
   }

   return new_acnt_object.id;
} FC_CAPTURE_AND_RETHROW((o)) }


void_result account_update_evaluator::do_evaluate( const account_update_operation& o )
{ try {
   database& d = db();

   try
   {
      if( o.owner )  verify_authority_accounts( d, *o.owner );
      if( o.active ) verify_authority_accounts( d, *o.active );
   }
   GRAPHENE_RECODE_EXC( internal_verify_auth_max_auth_exceeded, account_update_max_auth_exceeded )
   GRAPHENE_RECODE_EXC( internal_verify_auth_account_not_found, account_update_auth_account_not_found )

   if( o.extensions.value.owner_special_authority.valid() )
      evaluate_special_authority( d, *o.extensions.value.owner_special_authority );
   if( o.extensions.value.active_special_authority.valid() )
      evaluate_special_authority( d, *o.extensions.value.active_special_authority );

   acnt = &o.account(d);

    // BTS-PQ-1: Prevent undoing PQ migration. Once an account has PQ keys,
    // a classical-only replacement is not permitted before sunset — this
    // would strand PQ-only authority and defeat the migration.
    // (R2-HF-10)
    if( d.is_pq_serialization_active() || d.get_global_properties().parameters.get_pq_emergency_sunset() )
    {
       if( o.owner && !acnt->owner.pq_key_auths.value.empty() &&
           o.owner->pq_key_auths.value.empty() )
          FC_THROW_EXCEPTION( fc::exception,
                              "Cannot remove all PQ keys from owner authority "
                              "for account '${a}' — PQ migration is irreversible "
                              "before sunset.",
                              ("a", acnt->name) );

       if( o.active && !acnt->active.pq_key_auths.value.empty() &&
           o.active->pq_key_auths.value.empty() )
          FC_THROW_EXCEPTION( fc::exception,
                              "Cannot remove all PQ keys from active authority "
                              "for account '${a}' — PQ migration is irreversible "
                              "before sunset.",
                              ("a", acnt->name) );

       if( o.new_options && acnt->options.pq_memo_key.value.valid() &&
           !o.new_options->pq_memo_key.value.valid() )
          FC_THROW_EXCEPTION( fc::exception,
                              "Cannot remove PQ memo key for account '${a}' "
                              "before sunset.",
                              ("a", acnt->name) );

        // BLOCKER-10 (N1): pq_memo_key is a trusted memo-registry anchor.
        // account_update under active authority alone must not set, clear, or
        // rotate it -- rotation goes through account_migrate_pq (owner path)
        // which updates the registry atomically. Reject any change of
        // pq_memo_key presence or value via account_update.
        if( o.new_options )
        {
           const bool current_has = acnt->options.pq_memo_key.value.valid();
           const bool proposed_has = o.new_options->pq_memo_key.value.valid();
           if( current_has != proposed_has )
              FC_THROW_EXCEPTION( fc::exception,
                                  "PQ memo key cannot be set or cleared via "
                                  "account_update; use account_migrate_pq with "
                                  "owner authority and registry update.",
                                  ("a", acnt->name) );
           if( current_has && proposed_has &&
               *o.new_options->pq_memo_key.value != *acnt->options.pq_memo_key.value )
              FC_THROW_EXCEPTION( fc::exception,
                                  "PQ memo key rotation is not permitted via "
                                  "account_update; use account_migrate_pq with "
                                  "owner authority.",
                                  ("a", acnt->name) );
        }
    }

   // BTS-PQ-1: Protected Profile owner-change delay (BSIP-150, Fork 2).
   // When pq_protected_profile_active is set and the account has a
   // protected profile, owner authority changes cannot take effect
   // immediately; they must be scheduled through the delay mechanism.
   if( d.get_global_properties().parameters.get_pq_protected_profile_active() )
   {
      if( o.owner && acnt->options.pq_protected_profile.value.valid() )
         FC_THROW_EXCEPTION( fc::exception,
                             "Owner authority change for account '${a}' requires the protected profile "
                             "owner-change delay; immediate owner changes are not permitted while the "
                             "protected profile is active.",
                             ("a", acnt->name) );
   }

   if( o.new_options.valid() )
      verify_account_votes( d, *o.new_options );

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result account_update_evaluator::do_apply( const account_update_operation& o )
{ try {
   database& d = db();

   bool sa_before = acnt->has_special_authority();

   // update account statistics
   if( o.new_options.valid() )
   {
      if ( o.new_options->voting_account != acnt->options.voting_account
           || o.new_options->votes != acnt->options.votes )
      {
         d.modify( acnt->statistics( d ), [&d,&o]( account_statistics_object& aso )
         {
            aso.is_voting = o.new_options->is_voting();
            aso.last_vote_time = d.head_block_time();
         } );
      }
   }

   // update account object
   d.modify( *acnt, [&o](account_object& a){
      if( o.owner )
      {
         a.owner = *o.owner;
         a.top_n_control_flags = 0;
      }
      if( o.active )
      {
         a.active = *o.active;
         a.top_n_control_flags = 0;
      }
      if( o.new_options )
      {
         a.options = *o.new_options;
         a.num_committee_voted = a.options.num_committee_voted();
      }
      if( o.extensions.value.owner_special_authority.valid() )
      {
         a.owner_special_authority = *(o.extensions.value.owner_special_authority);
         a.top_n_control_flags = 0;
      }
      if( o.extensions.value.active_special_authority.valid() )
      {
         a.active_special_authority = *(o.extensions.value.active_special_authority);
         a.top_n_control_flags = 0;
      }
   });

   bool sa_after = acnt->has_special_authority();

   if( sa_before && (!sa_after) )
   {
      const auto& sa_idx = d.get_index_type< special_authority_index >().indices().get<by_account>();
      auto sa_it = sa_idx.find( o.account );
      assert( sa_it != sa_idx.end() );
      d.remove( *sa_it );
   }
   else if( (!sa_before) && sa_after )
   {
      d.create< special_authority_object >( [&]( special_authority_object& sa )
      {
         sa.account = o.account;
      } );
   }

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result account_whitelist_evaluator::do_evaluate(const account_whitelist_operation& o)
{ try {
   database& d = db();

   listed_account = &o.account_to_list(d);
   if( !d.get_global_properties().parameters.allow_non_member_whitelists )
      FC_ASSERT( o.authorizing_account(d).is_lifetime_member(), "The authorizing account must be a lifetime member." );

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result account_whitelist_evaluator::do_apply(const account_whitelist_operation& o)
{ try {
   database& d = db();

   d.modify(*listed_account, [&o](account_object& a) {
      if( o.new_listing & o.white_listed )
         a.whitelisting_accounts.insert(o.authorizing_account);
      else
         a.whitelisting_accounts.erase(o.authorizing_account);

      if( o.new_listing & o.black_listed )
         a.blacklisting_accounts.insert(o.authorizing_account);
      else
         a.blacklisting_accounts.erase(o.authorizing_account);
   });

   /** for tracking purposes only, this state is not needed to evaluate */
   d.modify( o.authorizing_account(d), [&]( account_object& a ) {
     if( o.new_listing & o.white_listed )
        a.whitelisted_accounts.insert( o.account_to_list );
     else
        a.whitelisted_accounts.erase( o.account_to_list );

     if( o.new_listing & o.black_listed )
        a.blacklisted_accounts.insert( o.account_to_list );
     else
        a.blacklisted_accounts.erase( o.account_to_list );
   });

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result account_upgrade_evaluator::do_evaluate(const account_upgrade_evaluator::operation_type& o)
{ try {
   database& d = db();

   account = &d.get(o.account_to_upgrade);
   FC_ASSERT(!account->is_lifetime_member());

   return {};
//} FC_CAPTURE_AND_RETHROW( (o) ) }
} FC_RETHROW_EXCEPTIONS( error, "Unable to upgrade account '${a}'", ("a",o.account_to_upgrade(db()).name) ) }

void_result account_upgrade_evaluator::do_apply(const account_upgrade_evaluator::operation_type& o)
{ try {
   database& d = db();

   d.modify(*account, [&](account_object& a) {
      if( o.upgrade_to_lifetime_member )
      {
         // Upgrade to lifetime member. I don't care what the account was before.
         a.statistics(d).process_fees(a, d);
         a.membership_expiration_date = time_point_sec::maximum();
         a.referrer = a.registrar = a.lifetime_referrer = a.get_id();
         a.lifetime_referrer_fee_percentage = GRAPHENE_100_PERCENT - a.network_fee_percentage;
      } else if( a.is_annual_member(d.head_block_time()) ) {
         // Renew an annual subscription that's still in effect.
         FC_ASSERT( d.head_block_time() <= HARDFORK_613_TIME );
         FC_ASSERT(a.membership_expiration_date - d.head_block_time() < fc::days(3650),
                   "May not extend annual membership more than a decade into the future.");
         a.membership_expiration_date += fc::days(365);
      } else {
         // Upgrade from basic account.
         FC_ASSERT( d.head_block_time() <= HARDFORK_613_TIME );
         a.statistics(d).process_fees(a, d);
         assert(a.is_basic_account(d.head_block_time()));
         a.referrer = a.get_id();
         a.membership_expiration_date = d.head_block_time() + fc::days(365);
      }
   });

   return {};
} FC_RETHROW_EXCEPTIONS( error, "Unable to upgrade account '${a}'", ("a",o.account_to_upgrade(db()).name) ) }

void_result account_migrate_pq_evaluator::do_evaluate( const account_migrate_pq_operation& o )
{ try {
   database& d = db();

   // BLOCKER-3: operation tag 79 exists only from PQ serialization activation
   // on. A node that accepted it earlier would produce a block that pre-fork
   // nodes cannot deserialize (unknown operation tag), splitting the network.
   FC_ASSERT( d.is_pq_serialization_active(),
              "account_migrate_pq is not enabled before the BTS-PQ-1 hardfork" );

   acnt = &d.get( o.account );
   FC_ASSERT( acnt != nullptr, "Account does not exist" );

   // Validate authority structure (signature checking happens at verify_authority level)
   if( o.owner )
   {
      FC_ASSERT( o.owner->num_auths() != 0, "Owner authority cannot be empty" );
      if( !o.migrate_address_auths )
         FC_ASSERT( acnt->owner.address_auths.size() == 0, "pq_migration_address_auths_present" );
      else
      {
         FC_ASSERT( !o.address_keys.empty(), "address_keys required when migrate_address_auths is true" );
         // N5 (GOV-8): reject zero-weight address_keys entries; they contribute
         // no weight and would silently drop the corresponding current address
         // authority. Per-key correspondence is enforced by F2; the zero-weight
         // check is mechanical and local.
         for( const auto& k : o.address_keys )
            FC_ASSERT( k.second > 0, "address_keys entry with zero weight for ${k}",
                       ("k", k.first) );
         share_type address_weight_sum = 0;
         for( const auto& a : acnt->owner.address_auths )
            address_weight_sum += a.second;
         share_type key_weight_sum = 0;
         for( const auto& k : o.address_keys )
            key_weight_sum += k.second;
         FC_ASSERT( address_weight_sum == key_weight_sum, "address_keys weights must match address_auths weights" );
      }
      FC_ASSERT( !o.owner->is_impossible(), "Owner authority threshold impossible to reach" );
      // BLOCKER-6: verify weights/thresholds against CURRENT state, not just new authority
      FC_ASSERT( o.owner->weight_threshold == acnt->owner.weight_threshold,
                 "Owner weight threshold must match current state" );
   }
   if( o.active )
   {
      FC_ASSERT( o.active->num_auths() != 0, "Active authority cannot be empty" );
      if( !o.migrate_address_auths )
         FC_ASSERT( acnt->active.address_auths.size() == 0, "pq_migration_address_auths_present" );
      else
      {
         FC_ASSERT( !o.address_keys.empty(), "address_keys required when migrate_address_auths is true" );
         // N5 (GOV-8): reject zero-weight address_keys entries; they contribute
         // no weight and would silently drop the corresponding current address
         // authority. Per-key correspondence is enforced by F2; the zero-weight
         // check is mechanical and local.
         for( const auto& k : o.address_keys )
            FC_ASSERT( k.second > 0, "address_keys entry with zero weight for ${k}",
                       ("k", k.first) );
         share_type address_weight_sum = 0;
         for( const auto& a : acnt->active.address_auths )
            address_weight_sum += a.second;
         share_type key_weight_sum = 0;
         for( const auto& k : o.address_keys )
            key_weight_sum += k.second;
         FC_ASSERT( address_weight_sum == key_weight_sum, "address_keys weights must match address_auths weights" );
      }
      FC_ASSERT( !o.active->is_impossible(), "Active authority threshold impossible to reach" );
      // BLOCKER-6: verify weights/thresholds against CURRENT state, not just new authority
      FC_ASSERT( o.active->weight_threshold == acnt->active.weight_threshold,
                 "Active weight threshold must match current state" );
   }
   if( o.new_memo_key )
   {
      // Memo key change requires active authority (checked at verify_authority)
   }

   // GLM F12: when both owner and active have address_auths and
   // migrate_address_auths is true, the same address_keys list is applied to
   // both authorities. Without separate replacement lists, we cannot guarantee
   // per-key correspondence. Refuse the operation to avoid silently applying
   // the wrong keys to one authority.
   if( o.migrate_address_auths && o.owner && o.active &&
       acnt->owner.address_auths.size() > 0 && acnt->active.address_auths.size() > 0 )
   {
      FC_THROW_EXCEPTION( fc::exception,
                          "account_migrate_pq: both owner and active have address_auths; "
                          "separate replacement key lists are required for each authority" );
   }

   // BTS-PQ-1: After fork or emergency sunset, migration authority must include PQ keys
   if( d.is_pq_serialization_active() )
   {
      if( o.owner && o.owner->pq_key_auths.value.empty() )
         FC_ASSERT( false, "Post-sunset migration requires PQ keys in owner authority" );
      if( o.active && o.active->pq_key_auths.value.empty() )
         FC_ASSERT( false, "Post-sunset migration requires PQ keys in active authority" );
   }

    return {};
} FC_RETHROW_EXCEPTIONS( error, "Unable to migrate account '${a}' to PQ", ("a",o.account) ) }

void_result account_migrate_pq_evaluator::do_apply( const account_migrate_pq_operation& o )
{ try {
   database& d = db();

   // GOV-15: Wrap authority swap + registry upsert in a single nested
   // transaction so both writes succeed or neither does. Prevents partial
   // migration state (PQ authorities swapped, registry stale) on crash.
   return d.with_transaction( [&]() -> void_result {
      d.modify( *acnt, [&]( account_object& a ) {
         if( o.owner )
         {
            authority new_owner = *o.owner;
            if( o.migrate_address_auths )
            {
               new_owner.address_auths.clear();
               new_owner.key_auths.clear();  // BLOCKER-6: never produce classical key_auths from migration op
               for( const auto& k : o.address_keys )
                  new_owner.pq_key_auths.value[k.first] = k.second;
            }
            a.owner = new_owner;
         }
         if( o.active )
         {
            authority new_active = *o.active;
            if( o.migrate_address_auths )
            {
               new_active.address_auths.clear();
               new_active.key_auths.clear();  // BLOCKER-6: never produce classical key_auths from migration op
               for( const auto& k : o.address_keys )
                  new_active.pq_key_auths.value[k.first] = k.second;
            }
            a.active = new_active;
         }
         // memo_key stays public_key_type (legacy); PQ memo keys go to the registry below
         if( o.new_memo_key )
            a.options.pq_memo_key.value = o.new_memo_key;
      });

      // BTS-PQ-1: Write PQ key registry entry when a new memo key is set.
      if( o.new_memo_key )
      {
         // PQ public key type stores raw bytes directly
         std::vector<char> key_bytes = o.new_memo_key->data();

         // Compute SHA-384 fingerprint of the public key bytes.
         // Use fc::sha384::hash instead of OpenSSL EVP directly (R0-CE-02).
         fc::sha384 fingerprint_hash = fc::sha384::hash(
            key_bytes.data(), key_bytes.size() );

         std::stringstream ss;
         ss << std::hex << std::setfill( '0' );
         for( unsigned int i = 0; i < fingerprint_hash.data_size(); ++i )
            ss << std::setw( 2 ) << static_cast<unsigned>( fingerprint_hash.data()[i] );
         std::string fingerprint = ss.str();

         // Upsert registry object for this account.
         const auto& idx = d.get_index_type< registry_index >().indices().get< by_account >();
         auto itr = idx.find( o.account );
         if( itr != idx.end() )
         {
            d.modify( *itr, [&]( registry_object& r ) {
               r.pq_memo_key = key_bytes;
               r.fingerprint = fingerprint;
            });
         }
         else
         {
            d.create< registry_object >( [&]( registry_object& r ) {
               r.account = o.account;
               r.pq_memo_key = key_bytes;
               r.fingerprint = fingerprint;
               r.witness_quorum = std::vector<char>();
            });
         }
      }

      return void_result();
   } );
} FC_RETHROW_EXCEPTIONS( error, "Unable to migrate account '${a}' to PQ", ("a",o.account) ) }


void_result recovery_commitment_evaluator::do_evaluate( const recovery_commitment_operation& o )
{ try {
   database& d = db();

   // BLOCKER-3: operation tag 80 exists only from PQ serialization activation
   // on. A node that accepted it earlier would produce a block that pre-fork
   // nodes cannot deserialize (unknown operation tag), splitting the network.
   FC_ASSERT( d.is_pq_serialization_active(),
              "recovery_commitment is not enabled before the BTS-PQ-1 hardfork" );

   // Gated behind pq_protected_profile_active chain parameter
   if( !d.get_global_properties().parameters.get_pq_protected_profile_active() )
      FC_THROW_EXCEPTION( fc::exception, "Protected profile recovery is not active" );

   const auto& account = o.account(d);
   FC_ASSERT( account.options.pq_protected_profile.value.valid(),
              "Account ${a} does not have a protected profile",
              ("a", o.account) );

   const auto& profile = *account.options.pq_protected_profile.value;

   // Validate commitment format
   FC_ASSERT( o.commitment != fc::sha256(), "Recovery commitment must not be empty" );

   // Validate guardians are from the protected profile
   for( const auto& guardian : o.guardian_approvals )
   {
      FC_ASSERT( profile.guardians.find( guardian ) != profile.guardians.end(),
                 "Guardian ${g} is not authorized for account ${a}",
                 ("g", guardian)("a", o.account) );
   }

   // Recovery MUST NOT rest on classical proof of possession (Spec 4.11).
   // The operation does not include a classical signature proof. The commitment
   // is a SHA-256 hash of the new owner authority. Resolution happens via
   // the recovery request process with the recovery_key and guardian quorum.

   // Expiration must be in the future and within the contest period
   uint32_t contest_period = profile.recovery_contest_period_sec;
   FC_ASSERT( o.expiration > d.head_block_time(),
              "Recovery commitment expiration must be in the future" );
   FC_ASSERT( o.expiration <= d.head_block_time() + contest_period,
              "Recovery commitment expiration exceeds contest period ${p} seconds",
              ("p", contest_period) );

   // Recovery key must be set if provided (optional for light profile)
   if( o.recovery_key )
   {
      FC_ASSERT( profile.light_profile || o.recovery_key->_key != fc::ecc::public_key_data(),
                 "Recovery key must be set for light profile" );
   }

   // Guardian quorum: for non-light profiles, at least majority of guardians
   if( !profile.light_profile && !profile.guardians.empty() )
   {
      uint32_t required = ( profile.guardians.size() / 2 ) + 1;
      FC_ASSERT( o.guardian_approvals.size() >= required,
                 "Insufficient guardian approvals: ${g}/${r}",
                 ("g", o.guardian_approvals.size())("r", required) );
   }

   // BLOCKER-5: recovery_commitment_operation is Fork 2 scope. In Fork 1 it is
   // reserved-but-rejected: no fee-taking no-op consensus op is shipped.
   FC_THROW_EXCEPTION( fc::exception,
      "recovery_commitment_operation is not implemented until Fork 2; "
      "tag 80 is reserved and rejected in BTS-PQ-1" );

   return {};
} FC_RETHROW_EXCEPTIONS( error, "Unable to evaluate recovery commitment for '${a}'", ("a",o.account) ) }


void_result recovery_commitment_evaluator::do_apply( const recovery_commitment_operation& o )
{ try {
   // Create a recovery commitment object that will be tracked
   // The actual recovery resolution happens through the recovery_request_operation
   // or via the contest period expiry

   // For now, we just validate and notify. The commitment hash is stored
   // in the operation itself and can be referenced by the recovery process.

   // Notify the account object that a recovery commitment exists.
   // (In a full implementation, this would create a recovery_commitment_object
   //  with the commitment hash, expiration, and guardian approvals.)
   // BTS-PQ-1: no account_options change yet; the commitment hash lives in
   // the operation itself and is referenced by the recovery process.
   // No-op modify removed to avoid a dead undo record.

   return {};
} FC_RETHROW_EXCEPTIONS( error, "Unable to apply recovery commitment for '${a}'", ("a",o.account) ) }

} } // graphene::chain
