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

#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/mlkem.hpp>

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace graphene { namespace chain {

namespace {

/// Validate the positional replacement key list for address-authority migration.
/// F2 requires tag 0 (ML-DSA-87), exact key length, positive weights, and no
/// duplicate replacement keys.
void validate_address_keys(
   const std::vector<std::pair<pq_public_key_type, weight_type>>& address_keys )
{
   FC_ASSERT( !address_keys.empty(),
              "address_keys required when migrate_address_auths is true" );
   flat_set<pq_public_key_type> seen;
   for( const auto& entry : address_keys )
   {
      const pq_public_key_type& key = entry.first;
      FC_ASSERT( key.which() == 0,
                 "address_keys entry must use ML-DSA-87 tag 0, got tag ${t}",
                 ("t", static_cast<unsigned>(key.which())) );
      FC_ASSERT( key.data_size() == fc::ML_DSA_87_PUBLIC_KEY_SIZE,
                 "address_keys entry must be ${n} bytes, got ${a}",
                 ("n", fc::ML_DSA_87_PUBLIC_KEY_SIZE)("a", key.data_size()) );
      FC_ASSERT( entry.second > 0,
                 "address_keys entry with zero weight for ${k}", ("k", key.to_string()) );
      FC_ASSERT( seen.insert( key ).second,
                 "duplicate address_keys entry for ${k}", ("k", key.to_string()) );
   }
}

/// Resolve the final authority for an address-authority migration from current
/// account state and the supplied slot authority. Preserves existing co-signers,
/// classical keys, and PQ keys unless the supplied slot explicitly replaces a
/// key set. Each current address authority is replaced positionally with the
/// same weight.
authority resolve_migrated_authority(
   const authority& current,
   const authority& supplied,
   const std::vector<std::pair<pq_public_key_type, weight_type>>& address_keys,
   const char* slot )
{
   FC_ASSERT( current.address_auths.size() > 0,
              "${s} authority has no address_auths to migrate", ("s", slot) );
   // The supplied slot may echo address_auths (protocol validation requires the
   // supplied authority to be non-impossible). Only current on-chain
   // address_auths are authoritative; they are replaced positionally below.
   FC_ASSERT( address_keys.size() == current.address_auths.size(),
              "${s} address_keys count ${k} must equal current address_auths count ${c}",
              ("s", slot)("k", address_keys.size())("c", current.address_auths.size()) );

   authority result = current;

   // Preserve existing account co-signers. Supplied additions are merged, but
   // an attempt to change an existing co-signer weight is rejected.
   for( const auto& acct : supplied.account_auths )
   {
      auto itr = result.account_auths.find( acct.first );
      if( itr != result.account_auths.end() )
         FC_ASSERT( itr->second == acct.second,
                    "conflicting weight for account co-signer ${a} in ${s} authority",
                    ("a", acct.first)("s", slot) );
      else
         result.account_auths[acct.first] = acct.second;
   }

   // A non-empty supplied set is an explicit replacement. An empty supplied
   // set preserves the current keys.
   if( !supplied.key_auths.empty() )
      result.key_auths = supplied.key_auths;
   if( !supplied.pq_key_auths.value.empty() )
      result.pq_key_auths.value = supplied.pq_key_auths.value;

   result.weight_threshold = supplied.weight_threshold;
   result.address_auths.clear();

   auto current_addr_itr = current.address_auths.begin();
   for( size_t i = 0; i < address_keys.size(); ++i, ++current_addr_itr )
   {
      const auto& replacement = address_keys[i];
      FC_ASSERT( replacement.second == current_addr_itr->second,
                 "${s} address_keys weight mismatch at position ${p}: expected ${e}, got ${g}",
                 ("s", slot)("p", i)
                 ("e", current_addr_itr->second)("g", replacement.second) );
      FC_ASSERT( result.pq_key_auths.value.find( replacement.first ) == result.pq_key_auths.value.end(),
                 "address_keys replacement duplicates existing PQ key in ${s} authority",
                 ("s", slot) );
      result.pq_key_auths.value[replacement.first] = replacement.second;
   }

   FC_ASSERT( !result.is_impossible(),
              "${s} authority threshold is impossible to reach after address migration",
              ("s", slot) );
   return result;
}

} // namespace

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

    }

   // BLOCKER-10 (N1): pq_memo_key is a trusted memo-registry anchor.
   // account_update must not set, clear, or rotate it regardless of activation
   // state or signing authority. Rotation goes through account_migrate_pq,
   // whose owner-authorized evaluator updates the account and registry together.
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

   // F2: address migration is positional against current account state. A
   // single flat replacement list cannot serve both owner and active when both
   // hold address_auths.
   FC_ASSERT( !o.migrate_address_auths || o.owner.valid() || o.active.valid(),
              "migrate_address_auths requires an owner or active authority update" );
   if( !o.migrate_address_auths )
      FC_ASSERT( o.address_keys.empty(),
                 "address_keys require migrate_address_auths to be true" );
   else
      validate_address_keys( o.address_keys );

   if( o.migrate_address_auths && o.owner && o.active &&
       acnt->owner.address_auths.size() > 0 && acnt->active.address_auths.size() > 0 )
   {
      FC_THROW_EXCEPTION( fc::exception,
                          "account_migrate_pq: both owner and active have address_auths; "
                          "separate replacement key lists are required for each authority" );
   }

   auto check_final_authority = [&]( const authority& final_auth, const char* slot )
   {
      FC_ASSERT( !final_auth.is_impossible(),
                 "${s} authority threshold impossible to reach after migration",
                 ("s", slot) );
      // After activation or emergency sunset, the resulting authority must
      // retain at least one PQ key so the account remains PQ-spendable.
      if( d.is_pq_serialization_active() ||
          d.get_global_properties().parameters.get_pq_emergency_sunset() )
      {
         FC_ASSERT( !final_auth.pq_key_auths.value.empty(),
                    "Post-sunset migration requires PQ keys in ${s} authority",
                    ("s", slot) );
      }
   };

   // Validate authority structure (signature checking happens at verify_authority level)
   if( o.owner )
   {
      FC_ASSERT( o.owner->num_auths() != 0, "Owner authority cannot be empty" );
      // BLOCKER-6: verify weights/thresholds against CURRENT state, not just new authority
      FC_ASSERT( o.owner->weight_threshold == acnt->owner.weight_threshold,
                 "Owner weight threshold must match current state" );
      if( !o.migrate_address_auths )
      {
         FC_ASSERT( acnt->owner.address_auths.size() == 0, "pq_migration_address_auths_present" );
         check_final_authority( *o.owner, "owner" );
      }
      else
      {
         authority final_owner = resolve_migrated_authority(
            acnt->owner, *o.owner, o.address_keys, "owner" );
         check_final_authority( final_owner, "owner" );
      }
   }
   if( o.active )
   {
      FC_ASSERT( o.active->num_auths() != 0, "Active authority cannot be empty" );
      // BLOCKER-6: verify weights/thresholds against CURRENT state, not just new authority
      FC_ASSERT( o.active->weight_threshold == acnt->active.weight_threshold,
                 "Active weight threshold must match current state" );
      if( !o.migrate_address_auths )
      {
         FC_ASSERT( acnt->active.address_auths.size() == 0, "pq_migration_address_auths_present" );
         check_final_authority( *o.active, "active" );
      }
      else
      {
         authority final_active = resolve_migrated_authority(
            acnt->active, *o.active, o.address_keys, "active" );
         check_final_authority( final_active, "active" );
      }
   }
   if( o.new_memo_key )
   {
      FC_ASSERT( o.new_memo_key->which() == 0,
                 "new_memo_key must use ML-KEM-1024 tag 0" );
      FC_ASSERT( o.new_memo_key->data_size() == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
                 "new_memo_key must be ${n} bytes, got ${a}",
                 ("n", fc::ML_KEM_1024_ENCAP_KEY_SIZE)("a", o.new_memo_key->data_size()) );
      // Memo key change requires owner authority (checked at verify_authority)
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
            a.owner = o.migrate_address_auths
               ? resolve_migrated_authority( a.owner, *o.owner, o.address_keys, "owner" )
               : *o.owner;
         }
         if( o.active )
         {
            a.active = o.migrate_address_auths
               ? resolve_migrated_authority( a.active, *o.active, o.address_keys, "active" )
               : *o.active;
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
            ss << std::setw( 2 )
               << static_cast<unsigned>(
                     static_cast<unsigned char>( fingerprint_hash.data()[ i ] ) );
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

   // BLOCKER-5 / F6: recovery_commitment_operation is Fork 2 scope. In Fork 1
   // it is reserved-but-rejected before fee charging or any state mutation so
   // no fee-taking no-op consensus operation is shipped.
   FC_THROW_EXCEPTION( fc::exception,
      "tag 80 is reserved and rejected in BTS-PQ-1; "
      "recovery_commitment_operation is Fork 2 scope" );

   return {};
} FC_RETHROW_EXCEPTIONS( error, "Unable to evaluate recovery commitment for '${a}'", ("a",o.account) ) }


void_result recovery_commitment_evaluator::do_apply( const recovery_commitment_operation& o )
{ try {
   // Unreachable in Fork 1: do_evaluate rejects tag 80 before apply.
   return {};
} FC_RETHROW_EXCEPTIONS( error, "Unable to apply recovery commitment for '${a}'", ("a",o.account) ) }

} } // graphene::chain
