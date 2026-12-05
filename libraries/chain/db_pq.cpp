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
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/transaction_evaluation_state.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/pq_rules.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/witness_object.hpp>

#include <fc/io/raw.hpp>

#include <graphene/protocol/pq_canary.hpp>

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

void database::pq_check_operation_allowed( const operation& op )const
{
   if( !HARDFORK_PQ1_PASSED( head_block_time() ) )
      return;
   const auto& pq_options = get_global_properties().parameters.extensions.value.pq_options;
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
