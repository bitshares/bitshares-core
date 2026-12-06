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
#include <graphene/protocol/pq.hpp>

/*
 * BSIP PQ-B sections 4 and 5: canary accounts, automatic disable, emergency ECDSA sunset and
 * the freeze of value-moving operations while both post-quantum families are disabled.
 *
 * A canary is detected when an applied operation requires the active or owner authority of a
 * canary account. That authority is the single canary key (threshold 1) until the account
 * itself changes it, which again needs the canary key. The check uses only the operations, so
 * it gives the same result when signatures are not checked (replay, block production).
 */

#include <graphene/chain/database.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/chain_property_object.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/transaction_evaluation_state.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_rules.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/pq_recovery_object.hpp>
#include <graphene/chain/witness_object.hpp>

#include <fc/io/raw.hpp>
#include <fc/crypto/pq.hpp>

#include <graphene/protocol/pq_canary.hpp>

#include <algorithm>

namespace graphene { namespace chain {

void database::create_pq_canary_accounts()
{
   const auto& name_idx = get_index_type<account_index>().indices().get<by_name>();
   flat_map<account_id_type, uint8_t> created;
   for( const auto& c : pq_canaries() )
   {
      // Names are reserved by convention only: if one is taken, append "-1", "-2", ...
      std::string name = c.account_name;
      for( uint32_t i = 1; name_idx.find( name ) != name_idx.end(); ++i )
         name = c.account_name + "-" + std::to_string( i );

      const auto& acct = create<account_object>( [this, &name, &c]( account_object& a ) {
         a.name = name;
         a.statistics = create<account_statistics_object>( [&a]( account_statistics_object& s ) {
                           s.owner = a.id;
                           s.name = a.name;
                        } ).id;
         a.owner = authority( 1, c.key, 1 );
         a.active = authority( 1, c.key, 1 );
         a.options.memo_key = c.key;
         a.options.voting_account = GRAPHENE_PROXY_TO_SELF_ACCOUNT;
         a.registrar = GRAPHENE_COMMITTEE_ACCOUNT;
         a.referrer = a.registrar;
         a.lifetime_referrer = a.registrar;
         a.network_fee_percentage = GRAPHENE_DEFAULT_NETWORK_PERCENT_OF_FEE;
         a.lifetime_referrer_fee_percentage = GRAPHENE_100_PERCENT - GRAPHENE_DEFAULT_NETWORK_PERCENT_OF_FEE;
         a.creation_block_num = head_block_num();
         a.creation_time = head_block_time();
      } );
      created[ acct.get_id() ] = c.id;
   }
   modify( get_global_properties(), [&created]( global_property_object& p ) {
      p.pq_state.canary_accounts = created;
   } );
}

void database::apply_fallen_pq_canaries( chain_parameters& params )const
{
   const auto& fallen = get_global_properties().pq_state.fallen_canaries;
   for( const auto id : fallen )
   {
      if( id == pq_canary_secp256k1 )
         continue;
      if( !params.extensions.value.pq_options.valid() )
         params.extensions.value.pq_options = pq_chain_options();
      params.extensions.value.pq_options->disabled_pq_schemes.insert( id );
   }
}

void database::process_pq_canaries()
{
   const auto& gpo = get_global_properties();
   if( gpo.pq_state.pending_canaries.empty() )
      return;
   const uint32_t now = head_block_num();
   vector<uint8_t> due;
   for( const auto& p : gpo.pq_state.pending_canaries )
      if( p.second <= now )
         due.push_back( p.first );
   if( due.empty() )
      return;
   modify( gpo, [this, &due]( global_property_object& p ) {
      for( const auto id : due )
      {
         p.pq_state.pending_canaries.erase( id );
         p.pq_state.fallen_canaries.insert( id );
         wlog( "Canary ${id} has fallen at block ${b}", ("id", id)("b", head_block_num()) );
      }
   } );
   modify( gpo, [this]( global_property_object& p ) {
      apply_fallen_pq_canaries( p.parameters );
      if( p.pending_parameters.valid() )
         apply_fallen_pq_canaries( *p.pending_parameters );
   } );
}

flat_set<uint8_t> database::pq_disabled_schemes()const
{
   const auto& o = get_global_properties().parameters.extensions.value.pq_options;
   return o.valid() ? o->disabled_pq_schemes : flat_set<uint8_t>();
}

void database::pq_check_operation_allowed( const operation& op )const
{
   if( !HARDFORK_PQ1_PASSED( head_block_time() ) )
      return;
   pq_check_sunset_rules( op, head_block_time() );

   // BSIP PQ-D section 3: a pending recovery freezes the account (the owner may still contest)
   // (a sentinel freeze as well, section 7; the owner may still confirm or lift it)
   if( ( !get_index_type<pq_recovery_index>().indices().empty()
         || !get_index_type<pq_sentinel_freeze_index>().indices().empty() )
       && !op.is_type<recovery_contest_operation>() && !op.is_type<sentinel_freeze_confirm_operation>() )
   {
      flat_set<account_id_type> active;
      flat_set<account_id_type> owner;
      vector<authority> other;
      operation_get_required_authorities( op, active, owner, other,
                                          MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( head_block_time() ) );
      for( const auto* accounts : { &active, &owner } )
         for( const auto& a : *accounts )
            FC_ASSERT( !is_pq_frozen( a ), "Account ${a} is frozen (BSIP PQ-D sections 3 and 7)",
                       ("a", a) );
   }
   const auto& pq_options = get_global_properties().parameters.extensions.value.pq_options;
   // BSIP PQ-B section 4: single-family accounts that need a disabled scheme are frozen until
   // they recover (PQ-D)
   if( pq_options.valid() && !pq_options->disabled_pq_schemes.empty()
       && !op.is_type<account_recovery_operation>() && !op.is_type<recovery_withdraw_operation>() )
   {
      flat_set<account_id_type> active;
      flat_set<account_id_type> owner;
      vector<authority> other;
      operation_get_required_authorities( op, active, owner, other,
                                          MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( head_block_time() ) );
      for( const auto* accounts : { &active, &owner } )
         for( const auto& a : *accounts )
            FC_ASSERT( !pq_account_frozen_by_disable( *this, a( *this ) ),
                       "Account ${a} needs a disabled post-quantum scheme and is frozen until it recovers "
                       "(BSIP PQ-B section 4)", ("a", a) );
   }
   if( !pq_options.valid() || !both_pq_families_disabled( pq_options->disabled_pq_schemes ) )
      return;
   FC_ASSERT( !is_value_moving_operation( op ),
              "Value-moving operations are frozen while both post-quantum families are disabled "
              "(BSIP PQ-B section 5.3)" );
}

void database::pq_detect_canary( const transaction_evaluation_state& eval_state, const operation& op )
{
   if( !HARDFORK_PQ1_PASSED( head_block_time() ) )
      return;
   const auto& gpo = get_global_properties();
   const auto& canaries = gpo.pq_state.canary_accounts;
   if( canaries.empty() )
      return;

   flat_set<account_id_type> active;
   flat_set<account_id_type> owner;
   vector<authority> other;
   operation_get_required_authorities( op, active, owner, other,
                                       MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( head_block_time() ) );
   active.insert( owner.begin(), owner.end() );

   for( const auto& id : active )
   {
      const auto itr = canaries.find( id );
      if( itr == canaries.end() )
         continue;
      const uint8_t canary = itr->second;
      if( gpo.pq_state.pending_canaries.count( canary ) || gpo.pq_state.fallen_canaries.count( canary ) )
         continue;
      const uint32_t effective = head_block_num() + 1 + pq_canary_delay_blocks;
      modify( gpo, [canary, effective]( global_property_object& p ) {
         p.pq_state.pending_canaries[ canary ] = effective;
      } );

      canary_triggered_operation vop;
      vop.canary = canary;
      vop.canary_account = id;
      if( eval_state._trx != nullptr )
         vop.trx_id = eval_state._trx->id();
      vop.effective_block_num = effective;
      push_applied_operation( vop );
      wlog( "Canary ${c} claimed by transaction ${t}; effect at block ${b}",
            ("c", canary)("t", vop.trx_id)("b", effective) );
   }
}

namespace {
   bool memo_pq_key_changed( const account_options& before, const account_options& after )
   {
      const auto& a = before.extensions.value.memo_pq_key;
      const auto& b = after.extensions.value.memo_pq_key;
      if( a.valid() != b.valid() )
         return true;
      return a.valid() && a->commitment() != b->commitment();
   }

   struct classify_visitor
   {
      typedef fc::optional<pq_delayed_change> result_type;
      const database& db;

      result_type spending( account_id_type a )const
      {
         pq_delayed_change c;
         c.account = a;
         c.delay = GRAPHENE_PQ_SPENDING_CHANGE_DELAY;
         return c;
      }

      template<typename Op>
      result_type operator()( const Op& )const { return {}; }

      result_type operator()( const account_update_operation& op )const
      {
         const account_object& acct = op.account( db );
         const auto& ext = op.extensions.value;
         bool owner = op.owner.valid() || ext.owner_special_authority.valid()
                      || ext.recovery_commitment.valid()    // PQ-D section 1
                      || ext.guardians.valid()              // PQ-D section 5
                      || ext.vault_delay.valid();           // PQ-D section 8
         // PQ-D section 7: adding a sentinel is an owner change, removing one takes 48 hours
         bool removes_sentinels = false;
         if( ext.sentinels.valid() )
         {
            if( std::includes( acct.sentinels.begin(), acct.sentinels.end(),
                               ext.sentinels->begin(), ext.sentinels->end() ) )
               removes_sentinels = true;
            else
               owner = true;
         }
         if( ext.owner_change_delay.valid() && *ext.owner_change_delay < acct.owner_change_delay )
            owner = true;   // lowering the delay is itself an owner change
         if( owner )
         {
            pq_delayed_change c;
            c.account = op.account;
            c.delay = std::max<uint32_t>( GRAPHENE_PQ_MIN_OWNER_CHANGE_DELAY, acct.owner_change_delay );
            c.is_owner = true;
            return c;
         }
         if( op.active.valid() || ext.active_special_authority.valid()
             || ( op.new_options.valid() && op.new_options->memo_key != acct.options.memo_key )
             || ( op.new_options.valid() && memo_pq_key_changed( acct.options, *op.new_options ) )
             || removes_sentinels )
            return spending( op.account );
         return {};   // votes, raising owner_change_delay: immediate
      }
      result_type operator()( const witness_update_operation& op )const
      { return op.new_signing_key.valid() ? spending( op.witness_account ) : result_type(); }
      result_type operator()( const witness_update_pq_keys_operation& op )const
      { return spending( op.witness_account ); }
      result_type operator()( const custom_authority_create_operation& op )const { return spending( op.account ); }
      result_type operator()( const custom_authority_update_operation& op )const { return spending( op.account ); }
      result_type operator()( const withdraw_permission_create_operation& op )const
      { return spending( op.withdraw_from_account ); }
      result_type operator()( const withdraw_permission_update_operation& op )const
      { return spending( op.withdraw_from_account ); }
   };

   struct zero_fee_visitor
   {
      typedef void result_type;
      template<typename Op>
      void operator()( Op& op )const { op.fee = asset(); }
   };
}

fc::optional<pq_delayed_change> pq_classify_change( const database& db, const operation& op )
{
   if( !HARDFORK_PQ1_PASSED( db.head_block_time() ) )
      return {};
   auto change = op.visit( classify_visitor{ db } );
   // BSIP PQ-D section 8: every other operation authorised by a vault account's active authority
   // is delayed as well, except the operations that protect accounts
   const bool protective = op.is_type<sentinel_cancel_operation>() || op.is_type<sentinel_freeze_operation>()
         || op.is_type<dispute_resolve_operation>() || op.is_type<account_recovery_operation>()
         || op.is_type<recovery_withdraw_operation>() || op.is_type<pending_change_recovery_operation>();
   // BSIP PQ-B section 4: value-moving operations of accounts that lost a family are delayed by
   // pq_family_loss_delay (operations inside proposals when the proposal executes)
   const bool family_loss = !db.pq_disabled_schemes().empty() && is_value_moving_operation( op )
                            && !op.is_type<proposal_create_operation>();
   if( !change.valid() && !protective )
   {
      flat_set<account_id_type> active;
      flat_set<account_id_type> owner;
      vector<authority> other;
      operation_get_required_authorities( op, active, owner, other,
                                          MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( db.head_block_time() ) );
      for( const auto& a : active )
      {
         if( owner.count( a ) )   // the fee payer is always listed as active; this one acts as owner
            continue;
         uint32_t vault_delay = a( db ).vault_delay;
         if( family_loss && pq_account_lost_family( db, a( db ) ) )
            vault_delay = std::max( vault_delay, pq_family_loss_delay );
         if( vault_delay > 0 && ( !change.valid() || vault_delay > change->delay ) )
         {
            pq_delayed_change c;
            c.account = a;
            c.delay = vault_delay;
            c.is_vault = true;
            change = c;
         }
      }
   }
   else if( change.valid() && !change->is_owner )
   {
      change->delay = std::max( change->delay, change->account( db ).vault_delay );   // at least the vault delay
      if( !db.pq_disabled_schemes().empty() && pq_account_lost_family( db, change->account( db ) ) )
         change->delay = std::max( change->delay, pq_family_loss_delay );   // PQ-B section 4
   }
   if( !change.valid() )
      return change;
   // Section 5: special accounts (committee, witness, relaxed committee, null, temp, proxy) and
   // canary accounts are exempt
   if( change->account.instance.value <= GRAPHENE_PROXY_TO_SELF_ACCOUNT.instance.value
       || db.get_global_properties().pq_state.canary_accounts.count( change->account ) )
      return {};
   return change;
}

uint32_t pq_min_blocks_for_delay( uint32_t delay, uint8_t block_interval )
{
   FC_ASSERT( block_interval > 0 );
   const uint64_t num = uint64_t( delay ) * 9;
   const uint64_t den = uint64_t( block_interval ) * 10;
   return static_cast<uint32_t>( ( num + den - 1 ) / den );
}

operation_result database::pq_apply_or_defer( transaction_evaluation_state& eval_state, const operation& op,
                                              bool is_virtual )
{ try {
   const auto change = pq_classify_change( *this, op );
   if( !change.valid() )
      return apply_operation( eval_state, op, is_virtual );

   // Section 3: at most 1 pending owner change and 4 other pending changes per account
   const auto& by_acct = get_index_type<pending_authority_change_index>().indices().get<by_account>();
   uint32_t owner_changes = 0;
   uint32_t other_changes = 0;
   uint32_t vault_operations = 0;
   for( auto itr = by_acct.lower_bound( change->account );
        itr != by_acct.end() && itr->account == change->account; ++itr )
      ++( itr->is_vault_operation ? vault_operations : itr->is_owner_change ? owner_changes : other_changes );
   if( change->is_vault )   // PQ-D section 8
      FC_ASSERT( vault_operations < GRAPHENE_PQ_MAX_PENDING_VAULT_OPERATIONS,
                 "Vault account ${a} already has ${n} pending operations", ("a", change->account)
                 ("n", vault_operations) );
   else if( change->is_owner )
      FC_ASSERT( owner_changes < GRAPHENE_PQ_MAX_PENDING_OWNER_CHANGES,
                 "Account ${a} already has a pending owner change", ("a", change->account) );
   else
      FC_ASSERT( other_changes < GRAPHENE_PQ_MAX_PENDING_OTHER_CHANGES,
                 "Account ${a} already has ${n} pending authority changes", ("a", change->account)
                 ("n", other_changes) );

   const auto which = op.which();
   FC_ASSERT( which >= 0 && size_t( which ) < _operation_evaluators.size() && _operation_evaluators[ which ],
              "No registered evaluator for operation ${op}", ("op", op) );
   const auto op_id = push_applied_operation( op, is_virtual );
   _operation_evaluators[ which ]->evaluate_deferred( eval_state, op );   // checks and pays the fee

   bool ecdsa_only = true;
   if( !eval_state._is_proposed_trx && eval_state._trx != nullptr )
      for( const auto& s : eval_state._trx->v2_signatures )
         if( s.is_type<pq_signature>() )
            ecdsa_only = false;

   operation stored = op;
   stored.visit( zero_fee_visitor() );
   const uint32_t submitted_block = head_block_num() + 1;
   const auto& obj = create<pending_authority_change_object>( [&]( pending_authority_change_object& o ) {
      o.account = change->account;
      o.op = stored;
      o.submitted_time = head_block_time();
      o.submitted_block = submitted_block;
      o.effective_time = head_block_time() + change->delay;
      o.effective_block_num = submitted_block
            + pq_min_blocks_for_delay( change->delay, get_global_properties().parameters.block_interval );
      o.is_owner_change = change->is_owner;
      o.signed_by_ecdsa_only = ecdsa_only;
      o.is_vault_operation = change->is_vault;
   } );

   const operation_result result = object_id_type( obj.id );
   set_applied_operation_result( op_id, result );
   return result;
} FC_CAPTURE_AND_RETHROW( (op) ) }

bool database::is_pq_history_anchor_block( fc::time_point_sec when, const witness_object& producer )const
{
   return when >= HARDFORK_PQ1_TIME + pq_history_anchor_delay
       && !get_dynamic_global_properties().pq_v1_history_root.valid()
       && pq_witness_has_pq_keys( producer, pq_disabled_schemes() );
}

fc::sha256 database::compute_pq_state_hash()const
{
   // BSIP PQ-C-1 section 2:
   // SHA3-256( "BTS-STATE/v1" || entry_1 || ... || entry_n || n ), entries in (space, type,
   // instance) order, entry = space (1) || type (1) || instance (8, LE) || size (4, LE) || bytes
   const auto& gpo = get_global_properties();
   const flat_set<witness_id_type> active_witnesses( gpo.active_witnesses.begin(), gpo.active_witnesses.end() );
   const flat_set<committee_member_id_type> active_committee( gpo.active_committee_members.begin(),
                                                              gpo.active_committee_members.end() );
   // section 1: fields written by plugins or depending on node options
   const auto normalized = [&]( const object& o ) -> vector<char> {
      const object_id_type id = o.id;
      if( id.space() == implementation_ids && id.type() == impl_account_statistics_object_type )
      {
         account_statistics_object s = static_cast<const account_statistics_object&>( o );
         s.most_recent_op = account_history_id_type();
         s.total_ops = 0;
         s.removed_ops = 0;
         return fc::raw::pack( s );
      }
      if( id.space() == protocol_ids && id.type() == witness_object_type )
      {
         witness_object w = static_cast<const witness_object&>( o );
         if( 0 == active_witnesses.count( w.get_id() ) )
            w.total_votes = 0;   // standby totals depend on track-standby-votes
         return fc::raw::pack( w );
      }
      if( id.space() == protocol_ids && id.type() == committee_member_object_type )
      {
         committee_member_object c = static_cast<const committee_member_object&>( o );
         if( 0 == active_committee.count( c.get_id() ) )
            c.total_votes = 0;
         return fc::raw::pack( c );
      }
      return o.pack();
   };
   const auto excluded = []( uint8_t space, uint8_t type ) {
      return ( space == protocol_ids && type == operation_history_object_type )              // plugins
          || ( space == implementation_ids && type == impl_transaction_history_object_type ) // skip flags
          || ( space == implementation_ids && type == impl_account_history_object_type );    // plugins
   };

   const auto le = []( fc::pq::sha3_256_encoder& enc, uint64_t v, size_t bytes ) {
      for( size_t i = 0; i < bytes; ++i )
         enc.put( static_cast<char>( ( v >> ( 8 * i ) ) & 0xff ) );
   };
   fc::pq::sha3_256_encoder enc;
   const std::string domain = "BTS-STATE/v1";
   enc.write( domain.data(), domain.size() );
   uint64_t count = 0;
   for( const uint8_t space : { uint8_t( protocol_ids ), uint8_t( implementation_ids ) } )
   {
      for( uint32_t type = 0; type < 256; ++type )
      {
         const index* idx = find_index( space, static_cast<uint8_t>( type ) );
         if( nullptr == idx || excluded( space, static_cast<uint8_t>( type ) ) )
            continue;
         uint64_t last = 0;
         bool first = true;
         idx->inspect_all_objects( [&]( const object& o ) {
            const uint64_t instance = o.id.instance();
            FC_ASSERT( first || instance > last, "State hash: index ${s}.${t} is not ordered by id",
                       ("s", space)("t", type) );
            first = false;
            last = instance;
            const vector<char> bytes = normalized( o );
            enc.put( static_cast<char>( space ) );
            enc.put( static_cast<char>( type ) );
            le( enc, instance, 8 );
            le( enc, bytes.size(), 4 );
            enc.write( bytes.data(), bytes.size() );
            ++count;
         } );
      }
   }
   le( enc, count, 8 );
   return enc.result();
}

void database::apply_pq_history_anchor( const signed_block& next_block, const witness_object& producer )
{
   const auto& dgp = get_dynamic_global_properties();
   // BSIP PQ-C-1 section 4: the state at the end of the last block before HF-PQ1, hashed before
   // the first block at or after HF-PQ1 changes it
   if( HARDFORK_PQ1_PASSED( next_block.timestamp ) && !dgp.pq_state_hash.valid() )
   {
      fc::sha256 h;
      if( _pq_state_hash_cache.valid() && _pq_state_hash_cache->first == head_block_id() )
         h = _pq_state_hash_cache->second;
      else
         h = compute_pq_state_hash();
      modify( dgp, [&h]( dynamic_global_property_object& d ) { d.pq_state_hash = h; } );
   }
   _pq_state_hash_cache.reset();
   const auto& anchor = next_block.extensions.value.history_anchor;
   if( dgp.pq_v1_history_root.valid() )
   {
      FC_ASSERT( !anchor.valid(), "The history anchor has already been set (BSIP PQ-C section 6)" );
      return;
   }
   if( is_pq_history_anchor_block( next_block.timestamp, producer ) )
   {
      // The block's post-quantum witness signatures (validate_block_header) cover the anchor
      FC_ASSERT( anchor.valid(), "This block must carry the history anchor (BSIP PQ-C section 6)" );
      const fc::sha256 root = pq_history_root( dgp.pq_history_frontier );
      FC_ASSERT( anchor->v1_history_root == root, "Wrong v1_history_root ${a}, expected ${r}",
                 ("a", anchor->v1_history_root)("r", root) );
      FC_ASSERT( dgp.pq_state_hash.valid() && anchor->state_hash == *dgp.pq_state_hash,
                 "Wrong state_hash ${a}, expected ${h} (BSIP PQ-C-1)", ("a", anchor->state_hash)("h", dgp.pq_state_hash) );
      FC_ASSERT( anchor->extensions.empty(), "Unknown history anchor extension (BSIP PQ-C section 6)" );
      modify( dgp, [&root]( dynamic_global_property_object& d ) {
         d.pq_v1_history_root = root;
         d.pq_history_frontier.clear();
      } );
      return;
   }
   FC_ASSERT( !anchor.valid(), "Only the history anchor block carries a history anchor (BSIP PQ-C section 6)" );
   const fc::sha256 leaf = pq_history_leaf( next_block.id() );
   modify( dgp, [&leaf]( dynamic_global_property_object& d ) {
      pq_history_append( d.pq_history_frontier, d.head_block_number, leaf );
   } );
}

void database::apply_pq3_sunset()
{
   // PQ-F section 2.3: pending changes submitted with ECDSA signatures only are cancelled
   const auto& changes = get_index_type<pending_authority_change_index>().indices();
   vector<pending_authority_change_id_type> cancelled;
   for( const auto& c : changes )
      if( c.signed_by_ecdsa_only )
         cancelled.push_back( c.get_id() );
   for( const auto& id : cancelled )
   {
      const auto& c = id( *this );
      pending_change_executed_operation vop;
      vop.account = c.account;
      vop.change = id;
      vop.success = false;
      remove( c );
      push_applied_operation( vop );
   }

   // section 2.4: proposals approved with ECDSA keys expire
   const auto& proposals = get_index_type<proposal_index>().indices();
   vector<proposal_id_type> expired;
   for( const auto& p : proposals )
      for( const auto& k : p.available_key_approvals )
         if( !is_pq_commitment( k ) )
         {
            expired.push_back( p.get_id() );
            break;
         }
   for( const auto& id : expired )
      remove( id( *this ) );
}

bool database::is_pq_frozen( account_id_type account )const
{
   const auto& idx = get_index_type<pq_recovery_index>().indices().get<by_account>();
   if( idx.find( account ) != idx.end() )
      return true;
   return find_active_sentinel_freeze( account ) != nullptr;
}

const pq_sentinel_freeze_object* database::find_active_sentinel_freeze( account_id_type account )const
{
   const auto& idx = get_index_type<pq_sentinel_freeze_index>().indices().get<by_account>();
   for( auto itr = idx.lower_bound( account ); itr != idx.end() && itr->account == account; ++itr )
      if( itr->is_active( head_block_time() ) )
         return &*itr;
   return nullptr;
}

void database::complete_pq_recovery( const pq_recovery_object& recovery, bool accepted )
{
   const account_id_type account = recovery.account;
   const authority new_owner = recovery.new_owner;
   const authority new_active = recovery.new_active;
   remove( recovery );

   modify( account( *this ), [accepted, &new_owner, &new_active]( account_object& a ) {
      if( accepted )
      {
         a.owner = new_owner;
         a.active = new_active;
      }
      a.recovery_commitment = pq_recovery_commitment_type();   // section 6: the key is spent
      a.recovery_confirmed = false;
   } );

   if( accepted )
   {
      // section 7: freezes confirmed by the replaced owner end
      const auto& freezes = get_index_type<pq_sentinel_freeze_index>().indices().get<by_account>();
      vector<pq_sentinel_freeze_id_type> ended;
      for( auto itr = freezes.lower_bound( account ); itr != freezes.end() && itr->account == account; ++itr )
         if( itr->is_active( head_block_time() ) )
            ended.push_back( itr->get_id() );
      for( const auto& id : ended )
         modify( id( *this ), [this]( pq_sentinel_freeze_object& f ) {
            f.confirmed = false;
            f.expires = std::min( f.expires, head_block_time() );
         } );

      // changes submitted under the replaced authorities do not survive the recovery
      const auto& idx = get_index_type<pending_authority_change_index>().indices().get<by_account>();
      vector<pending_authority_change_id_type> cancelled;
      for( auto itr = idx.lower_bound( account ); itr != idx.end() && itr->account == account; ++itr )
         cancelled.push_back( itr->get_id() );
      for( const auto& id : cancelled )
      {
         pending_change_executed_operation vop;
         vop.account = account;
         vop.change = id;
         vop.success = false;
         remove( id( *this ) );
         push_applied_operation( vop );
      }
   }

   recovery_completed_operation vop;
   vop.account = account;
   vop.accepted = accepted;
   push_applied_operation( vop );
}

void database::process_pq_recoveries()
{
   const auto& idx = get_index_type<pq_recovery_index>().indices().get<by_effective_time>();
   vector<pq_recovery_id_type> due;
   for( auto itr = idx.begin(); itr != idx.end() && itr->effective_time <= head_block_time(); ++itr )
      if( !itr->contested && itr->effective_block_num <= head_block_num() )
         due.push_back( itr->get_id() );
   for( const auto& id : due )
      complete_pq_recovery( id( *this ), true );

   // section 7: unconfirmed sentinel freezes are kept for the limit window only
   const auto& freezes = get_index_type<pq_sentinel_freeze_index>().indices().get<by_frozen_at>();
   vector<pq_sentinel_freeze_id_type> old;
   for( auto itr = freezes.begin();
        itr != freezes.end() && itr->frozen_at + pq_sentinel_freeze_window <= head_block_time(); ++itr )
      if( !itr->is_active( head_block_time() ) )
         old.push_back( itr->get_id() );
   for( const auto& id : old )
      remove( id( *this ) );
}

void database::process_pending_authority_changes()
{
   const auto& idx = get_index_type<pending_authority_change_index>().indices().get<by_effective_time>();
   vector<pending_authority_change_id_type> due;
   for( auto itr = idx.begin(); itr != idx.end() && itr->effective_time <= head_block_time(); ++itr )
      if( itr->effective_block_num <= head_block_num()   // section 4: halt-safe
          && !is_pq_frozen( itr->account ) )             // PQ-D: nothing executes during a freeze
         due.push_back( itr->get_id() );

   for( const auto& id : due )
   {
      const auto& c = id( *this );
      pending_change_executed_operation vop;
      vop.account = c.account;
      vop.change = id;
      const operation delayed = c.op;
      remove( c );

      transaction_evaluation_state es( this );
      es.skip_fee_schedule_check = true;   // the fee was paid at submission
      try
      {
         try_push_virtual_operation( es, delayed );
         vop.success = true;
      }
      catch( const fc::exception& e )
      {
         wlog( "Pending authority change ${id} failed when due: ${e}", ("id", id)("e", e.to_detail_string()) );
      }
      push_applied_operation( vop );
   }
}

namespace {
   struct sunset_visitor
   {
      typedef void result_type;
      bool pq3 = false;

      template<typename T>
      void operator()( const T& )const {}

      void no_v1_memo( const optional<memo_data>& memo )const
      {
         FC_ASSERT( !memo.valid(), "New memos must use memo_data_v2 after HF-PQ2 (BSIP PQ-F section 1)" );
      }
      void no_ecdh_key( const account_options& options )const
      {
         const auto& k = options.extensions.value.memo_pq_key;
         FC_ASSERT( !pq3 || !k.valid() || !k->ecdh.valid(),
                    "memo_pq_key may not contain an ECDH key after HF-PQ3 (BSIP PQ-F section 2)" );
      }

      void no_ecdh_memo( const optional<memo_data_v2>& m )const
      {
         if( pq3 && m.valid() )
            for( const auto& c : m->message.kem_ciphertexts )
               FC_ASSERT( c.id != fc::pq::hybrid::component::ecdh_secp256k1,
                          "ECDH memos can no longer be created after HF-PQ3 (BSIP PQ-F section 2)" );
      }

      void operator()( const transfer_operation& op )const
      {
         no_v1_memo( op.memo );
         no_ecdh_memo( op.extensions.value.memo_v2 );
      }
      void operator()( const override_transfer_operation& op )const
      {
         no_v1_memo( op.memo );
         no_ecdh_memo( op.extensions.value.memo_v2 );
      }
      void operator()( const withdraw_permission_claim_operation& op )const { no_v1_memo( op.memo ); }
      void operator()( const asset_issue_operation& op )const
      {
         no_v1_memo( op.memo );
         no_ecdh_memo( op.extensions.value.memo_v2 );
      }
      void operator()( const htlc_create_operation& op )const
      {
         no_v1_memo( op.extensions.value.memo );
         no_ecdh_memo( op.extensions.value.memo_v2 );
         FC_ASSERT( op.preimage_hash.is_type<fc::sha256>() || op.preimage_hash.is_type<htlc_algo_sha3_256>(),
                    "Only SHA-256 and SHA3-256 HTLC preimage hashes can be created after HF-PQ2 "
                    "(BSIP PQ-E section 4)" );
      }
      void operator()( const account_create_operation& op )const { no_ecdh_key( op.options ); }
      void operator()( const account_update_operation& op )const
      {
         if( op.new_options.valid() )
            no_ecdh_key( *op.new_options );
      }
   };
}

void pq_check_sunset_rules( const operation& op, fc::time_point_sec now )
{
   if( !HARDFORK_PQ2_PASSED( now ) )
      return;
   sunset_visitor v;
   v.pq3 = HARDFORK_PQ3_PASSED( now );
   op.visit( v );
}

void pq_check_new_authority( const database& db, const authority& auth, const char* what )
{
   if( !HARDFORK_PQ2_PASSED( db.head_block_time() ) )
      return;
   const auto get_active = [&db]( account_id_type id ) -> const authority* {
      const auto* a = db.find( id );
      return a ? &a->active : nullptr;
   };
   FC_ASSERT( is_dual_family_authority( auth, get_active, db.get_global_properties().parameters.max_authority_depth ),
              "The ${w} authority must be dual-family after HF-PQ2 (BSIP PQ-F section 1)", ("w", what) );
}

void pq_check_memo_v2_recipient( const database& db, const memo_data_v2& memo, const account_object& to )
{
   FC_ASSERT( HARDFORK_PQ1_PASSED( db.head_block_time() ), "memo_v2 is not allowed before HF-PQ1" );
   const auto& to_key = to.options.extensions.value.memo_pq_key;
   FC_ASSERT( to_key.valid(), "Recipient ${to} has no memo_pq_key", ("to", to.name) );
   FC_ASSERT( memo.to == to_key->commitment(), "memo_v2 is not encrypted to the memo_pq_key of the recipient" );
   vector<fc::pq::hybrid::component> ids;
   for( const auto& c : memo.message.kem_ciphertexts )
      ids.push_back( c.id );
   FC_ASSERT( ids == to_key->components(), "memo_v2 components do not match the memo_pq_key of the recipient" );
}

fc::time_point_sec pq_liveness_time()
{
   return HARDFORK_PQ1_TIME + GRAPHENE_PQ_LIVENESS_DELAY;
}

bool pq_owner_is_dual_family( const database& db, const account_object& account )
{
   const auto get_active = [&db]( account_id_type id ) -> const authority* {
      const auto* acc = db.find( id );
      return acc ? &acc->active : nullptr;
   };
   return is_dual_family_authority( account.owner, get_active,
                                    db.get_global_properties().parameters.max_authority_depth );
}

bool is_light_profile_authority( const authority& auth )
{
   if( auth.key_auths.empty() || !auth.account_auths.empty() || !auth.address_auths.empty() )
      return false;
   for( const auto& k : auth.key_auths )
   {
      const auto s = pq_commitment_scheme( k.first );
      if( !s || *s != fc::pq::scheme::ml_dsa_65 )
         return false;
   }
   return true;
}

void pq_check_new_active_authority( const database& db, const account_object& account,
                                    const authority& active, const authority& owner_after )
{
   if( !HARDFORK_PQ2_PASSED( db.head_block_time() ) )
      return;
   const auto get_active = [&db]( account_id_type id ) -> const authority* {
      const auto* a = db.find( id );
      return a ? &a->active : nullptr;
   };
   const uint32_t depth = db.get_global_properties().parameters.max_authority_depth;
   if( is_dual_family_authority( active, get_active, depth ) )
      return;
   FC_ASSERT( is_light_profile_authority( active ),
              "The active authority must be dual-family or the light profile after HF-PQ2 (BSIP PQ-F section 1)" );
   FC_ASSERT( account.has_confirmed_recovery(),
              "The light profile needs a confirmed recovery commitment (BSIP PQ-D section 9)" );
   FC_ASSERT( is_dual_family_authority( owner_after, get_active, depth ),
              "The light profile needs a dual-family owner authority (BSIP PQ-D section 9)" );
}

bool pq_witness_has_pq_keys( const witness_object& w, const flat_set<uint8_t>& disabled )
{
   for( const auto& k : w.pq_signing_keys )
   {
      const auto s = pq_commitment_scheme( k );
      if( s && !disabled.count( static_cast<uint8_t>( *s ) ) )
         return true;
   }
   return false;
}

flat_set<account_id_type> pq_counted_approvals( const database& db, const proposal_object& proposal,
                                                const flat_set<account_id_type>& approvals )
{
   if( db.head_block_time() < pq_liveness_time()
       || ( !proposal.required_active_approvals.count( GRAPHENE_COMMITTEE_ACCOUNT )
            && !proposal.required_owner_approvals.count( GRAPHENE_COMMITTEE_ACCOUNT ) ) )
      return approvals;
   const auto& members = GRAPHENE_COMMITTEE_ACCOUNT( db ).active.account_auths;
   flat_set<account_id_type> single_family;
   for( const auto& member : members )
      if( !pq_owner_is_dual_family( db, member.first( db ) ) )
         single_family.insert( member.first );
   // Liveness guard: with fewer than min_committee_member_count PQ-ready members the committee
   // could not act at all, so every approval still counts (same guard as the witness schedule)
   if( members.size() - single_family.size()
         < db.get_chain_properties().immutable_parameters.min_committee_member_count )
      return approvals;
   flat_set<account_id_type> counted = approvals;
   for( const auto& id : single_family )
      counted.erase( id );
   return counted;
}

pq_authority_view::pq_authority_view( const database& db ) : _db( db )
{
   if( HARDFORK_PQ1_PASSED( db.head_block_time() ) )
      _disabled = db.pq_disabled_schemes();
   _max_depth = db.get_global_properties().parameters.max_authority_depth;
}

const authority* pq_authority_view::active( account_id_type id ) { return get( id, false ); }
const authority* pq_authority_view::owner( account_id_type id ) { return get( id, true ); }

const authority* pq_authority_view::get( account_id_type id, bool owner )
{
   const auto& acc = id( _db );
   const authority& stored = owner ? acc.owner : acc.active;
   if( _disabled.empty() )
      return &stored;
   const auto key = std::make_pair( id, owner );
   auto itr = _reduced.find( key );
   if( itr == _reduced.end() )
   {
      const auto get_active = [this]( account_id_type a ) -> const authority* {
         const auto* o = _db.find( a );
         return o ? &o->active : nullptr;
      };
      itr = _reduced.emplace( key, pq_remaining_family_authority( stored, _disabled, get_active, _max_depth ) ).first;
   }
   return itr->second.valid() ? &*itr->second : &stored;
}

bool pq_account_lost_family( const database& db, const account_object& account )
{
   const auto disabled = db.pq_disabled_schemes();
   if( disabled.empty() || !HARDFORK_PQ1_PASSED( db.head_block_time() ) )
      return false;
   const auto get_active = [&db]( account_id_type a ) -> const authority* {
      const auto* o = db.find( a );
      return o ? &o->active : nullptr;
   };
   const uint32_t depth = db.get_global_properties().parameters.max_authority_depth;
   return pq_remaining_family_authority( account.owner, disabled, get_active, depth ).valid()
       || pq_remaining_family_authority( account.active, disabled, get_active, depth ).valid();
}

bool pq_account_frozen_by_disable( const database& db, const account_object& account )
{
   const auto disabled = db.pq_disabled_schemes();
   if( disabled.empty() || !HARDFORK_PQ1_PASSED( db.head_block_time() )
       || db.get_global_properties().pq_state.canary_accounts.count( account.get_id() ) )   // claims stay possible
      return false;
   const auto get_active = [&db]( account_id_type a ) -> const authority* {
      const auto* o = db.find( a );
      return o ? &o->active : nullptr;
   };
   const uint32_t depth = db.get_global_properties().parameters.max_authority_depth;
   // a dual-family authority keeps working with the remaining family
   const auto lost = [&]( const authority& auth ) {
      return pq_authority_needs_disabled_scheme( auth, disabled )
          && !pq_remaining_family_authority( auth, disabled, get_active, depth ).valid();
   };
   return lost( account.owner ) && lost( account.active );
}

bool pq_witness_is_dual_family( const witness_object& w, const flat_set<uint8_t>& disabled )
{
   for( const auto fam : { fc::pq::family::lattice, fc::pq::family::hash_based } )
   {
      bool available = false;   // the family still has a scheme that is not disabled
      for( uint8_t id = 1; id < 16; ++id )
         if( fc::pq::is_supported( id ) && !disabled.count( id )
             && fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( id ) ).fam == fam )
            available = true;
      if( !available )
         continue;
      bool has_key = false;
      for( const auto& k : w.pq_signing_keys )
      {
         const auto s = pq_commitment_scheme( k );
         if( s && !disabled.count( static_cast<uint8_t>( *s ) ) && fc::pq::get_scheme_info( *s ).fam == fam )
            has_key = true;
      }
      if( !has_key )
         return false;
   }
   return true;
}

bool is_pq_fast_path_disable( const chain_parameters& in_force, const vector<operation>& ops )
{
   if( ops.size() != 1 || !ops.front().is_type<committee_member_update_global_parameters_operation>() )
      return false;
   const auto& proposed = ops.front().get<committee_member_update_global_parameters_operation>().new_parameters;
   const auto& new_pq = proposed.extensions.value.pq_options;
   if( !new_pq.valid() )
      return false;
   const auto& cur_pq = in_force.extensions.value.pq_options;
   const flat_set<uint8_t> current = cur_pq.valid() ? cur_pq->disabled_pq_schemes : flat_set<uint8_t>();

   bool adds = false;
   for( const auto id : current )
      if( !new_pq->disabled_pq_schemes.count( id ) )
         return false;   // re-enables a scheme
   for( const auto id : new_pq->disabled_pq_schemes )
   {
      if( current.count( id ) )
         continue;
      if( !fc::pq::is_supported( id )
          || fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( id ) ).fam != fc::pq::family::lattice )
         return false;
      adds = true;
   }
   if( !adds )
      return false;

   // Everything else must be unchanged
   chain_parameters rest = proposed;
   rest.extensions.value.pq_options->disabled_pq_schemes = current;
   if( !cur_pq.valid() )
   {
      // No options in force: the proposal may only add default options with the disabled ids
      if( fc::raw::pack( *rest.extensions.value.pq_options ) != fc::raw::pack( pq_chain_options() ) )
         return false;
      rest.extensions.value.pq_options.reset();
   }
   return fc::raw::pack( rest ) == fc::raw::pack( in_force );
}

const chain_parameters& pq_parameters_in_force( const database& db )
{
   const auto& gpo = db.get_global_properties();
   return gpo.pending_parameters.valid() ? *gpo.pending_parameters : gpo.parameters;
}

bool has_pq_fast_path_approvals( const database& db, const proposal_object& proposal )
{
   const auto& gpo = db.get_global_properties();
   const auto& approvals = proposal.available_active_approvals;

   size_t witnesses = 0;
   for( const auto& w : gpo.active_witnesses )
      if( approvals.count( w( db ).witness_account ) )
         ++witnesses;
   size_t members = 0;
   for( const auto& c : gpo.active_committee_members )
      if( approvals.count( c( db ).committee_member_account ) )
         ++members;

   return !gpo.active_witnesses.empty() && !gpo.active_committee_members.empty()
       && witnesses * 3 >= gpo.active_witnesses.size() * 2
       && members * 3 >= gpo.active_committee_members.size() * 2;
}

} } // graphene::chain
