/*
 * Copyright (c) 2017 Cryptonomex, Inc., and contributors.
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

#include <graphene/app/database_api.hpp>
#include <graphene/app/archive_tier.hpp>

#include "database_api_impl.hxx"

#include <graphene/app/util.hpp>

#include <memory>
#include <graphene/chain/anchor_object.hpp>
#include <graphene/chain/get_config.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/pruning_policy.hpp>
#include <graphene/chain/state_snapshot.hpp>
#include <graphene/chain/stealth_evaluator.hpp>
#include <graphene/chain/stealth_object.hpp>
#include <graphene/protocol/pts_address.hpp>
#include <graphene/protocol/restriction_predicate.hpp>
#include <graphene/protocol/pq_key.hpp>

#include <fc/crypto/hex.hpp>
#include <fc/io/raw.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/rpc/api_connection.hpp>

#include <boost/range/iterator_range.hpp>

#include <cctype>

using namespace graphene::chain;
namespace {

uint64_t load_u64_le( const char* p )
{
   uint64_t v = 0;
   for( int i = 7; i >= 0; --i )
      v = (v << 8) | uint8_t(p[i]);
   return v;
}

} // namespace

template class fc::api<graphene::app::database_api>;

namespace graphene { namespace app {

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Constructors                                                     //
//                                                                  //
//////////////////////////////////////////////////////////////////////

database_api::database_api( graphene::chain::database& db, const application_options* app_options )
: my( std::make_shared<database_api_impl>( db, app_options ) )
{ // Nothing else to do
}

database_api::~database_api() = default;

database_api_helper::database_api_helper( graphene::chain::database& db, const application_options* app_options )
:_db(db), _app_options(app_options)
{ // Nothing else to do
}

database_api_helper::database_api_helper( const graphene::app::application& app )
:_db( *app.chain_database() ), _app_options( &app.get_options() )
{ // Nothing else to do
}

database_api_impl::database_api_impl( graphene::chain::database& db, const application_options* app_options )
:database_api_helper( db, app_options )
{
   dlog("creating database api ${x}", ("x",int64_t(this)) );
   _new_connection = _db.new_objects.connect([this](const vector<object_id_type>& ids,
                                                    const flat_set<account_id_type>& impacted_accounts) {
                                on_objects_new(ids, impacted_accounts);
                                });
   _change_connection = _db.changed_objects.connect([this](const vector<object_id_type>& ids,
                                                           const flat_set<account_id_type>& impacted_accounts) {
                                on_objects_changed(ids, impacted_accounts);
                                });
   _removed_connection = _db.removed_objects.connect([this](const vector<object_id_type>& ids,
                                                            const vector<const object*>& objs,
                                                            const flat_set<account_id_type>& impacted_accounts) {
                                on_objects_removed(ids, objs, impacted_accounts);
                                });
   _applied_block_connection = _db.applied_block.connect([this](const signed_block&){ on_applied_block(); });

   _pending_trx_connection = _db.on_pending_transaction.connect([this](const signed_transaction& trx ){
                                if( _pending_trx_callback )
                                   _pending_trx_callback( fc::variant(trx, GRAPHENE_MAX_NESTED_OBJECTS) );
                      });
   try
   {
      amount_in_collateral_index = &_db.get_index_type< primary_index< call_order_index > >()
                                    .get_secondary_index<graphene::api_helper_indexes::amount_in_collateral_index>();
   }
   catch( const fc::assert_exception& )
   {
      amount_in_collateral_index = nullptr;
   }

   try
   {
      asset_in_liquidity_pools_index = &_db.get_index_type< primary_index< liquidity_pool_index > >()
            .get_secondary_index<graphene::api_helper_indexes::asset_in_liquidity_pools_index>();
   }
   catch( const fc::assert_exception& )
   {
      asset_in_liquidity_pools_index = nullptr;
   }

   try
   {
      next_object_ids_index = &_db.get_index_type< primary_index< simple_index< chain_property_object > > >()
                                    .get_secondary_index<graphene::api_helper_indexes::next_object_ids_index>();
   }
   catch( const fc::assert_exception& )
   {
      next_object_ids_index = nullptr;
   }

}

database_api_impl::~database_api_impl()
{
   dlog("freeing database api ${x}", ("x",int64_t(this)) );
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Objects                                                          //
//                                                                  //
//////////////////////////////////////////////////////////////////////

fc::variants database_api::get_objects( const vector<object_id_type>& ids, optional<bool> subscribe )const
{
   return my->get_objects( ids, subscribe );
}

fc::variants database_api_impl::get_objects( const vector<object_id_type>& ids, optional<bool> subscribe )const
{
   bool to_subscribe = get_whether_to_subscribe( subscribe );
   fc::variants result;
   result.reserve(ids.size());

   // R2-HF-08: Wrap serialization in scoped_pq_format so PQ-gated fields
   // (authorities with pq_key_auths, signed_transaction with pq_signatures)
   // are included when PQ serialization is active. Without this, RPC clients
   // reading objects in legacy format would silently drop PQ fields.
   fc::raw::scoped_pq_format fmt(
      _db.is_pq_serialization_active() ? fc::raw::pq_format::current : fc::raw::pq_format::legacy );

   std::transform(ids.begin(), ids.end(), std::back_inserter(result),
                  [this,to_subscribe](object_id_type id) -> fc::variant {
      if(auto obj = _db.find_object(id))
      {
         if( to_subscribe && !id.is<operation_history_id_type>() && !id.is<account_history_id_type>() )
            this->subscribe_to_item( id );
         return obj->to_variant();
      }
      // P-6: if pruning is enabled and the object type is prunable, a missing
      // object means it was pruned below the horizon — throw a distinguishable
      // error instead of silently returning null (§4 of PUBLIC_SPEC.md).
      if( _db.pruning_enabled() && cse::pruning_policy::may_prune(id.space(), id.type()) )
      {
         FC_THROW_EXCEPTION( fc::key_not_found_exception,
                             "object ${id} pruned below oldest trusted pin ${p}",
                             ("id", id)("p", _db.oldest_trusted_pin()) );
      }
      return {};
   });

   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Subscriptions                                                    //
//                                                                  //
//////////////////////////////////////////////////////////////////////

void database_api::set_subscribe_callback( std::function<void(const variant&)> cb, bool notify_remove_create )
{
   my->set_subscribe_callback( cb, notify_remove_create );
}

void database_api_impl::set_subscribe_callback( std::function<void(const variant&)> cb, bool notify_remove_create )
{
   if( notify_remove_create )
   {
      FC_ASSERT( _app_options && _app_options->enable_subscribe_to_all,
                 "Subscribing to universal object creation and removal is disallowed in this server." );
   }

   cancel_all_subscriptions(false, false);

   _subscribe_callback = cb;
   _notify_remove_create = notify_remove_create;
}

void database_api::set_auto_subscription( bool enable )
{
   my->set_auto_subscription( enable );
}

void database_api_impl::set_auto_subscription( bool enable )
{
   _enabled_auto_subscription = enable;
}

void database_api::set_pending_transaction_callback( std::function<void(const variant&)> cb )
{
   my->set_pending_transaction_callback( cb );
}

void database_api_impl::set_pending_transaction_callback( std::function<void(const variant&)> cb )
{
   _pending_trx_callback = cb;
}

void database_api::set_block_applied_callback( std::function<void(const variant& block_id)> cb )
{
   my->set_block_applied_callback( cb );
}

void database_api_impl::set_block_applied_callback( std::function<void(const variant& block_id)> cb )
{
   _block_applied_callback = cb;
}

void database_api::cancel_all_subscriptions()
{
   my->cancel_all_subscriptions(true, true);
}

void database_api_impl::cancel_all_subscriptions( bool reset_callback, bool reset_market_subscriptions )
{
   if ( reset_callback )
      _subscribe_callback = std::function<void(const fc::variant&)>();

   if ( reset_market_subscriptions )
      _market_subscriptions.clear();

   _notify_remove_create = false;
   _subscribed_accounts.clear();
   static fc::bloom_parameters param(10000, 1.0/100, 1024*8*8*2);
   _subscribe_filter = fc::bloom_filter(param);
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Blocks and transactions                                          //
//                                                                  //
//////////////////////////////////////////////////////////////////////

optional<maybe_signed_block_header> database_api::get_block_header(
            uint32_t block_num, const optional<bool>& with_witness_signature )const
{
   bool with_signature = ( with_witness_signature.valid() && *with_witness_signature );
   return my->get_block_header( block_num, with_signature );
}

optional<maybe_signed_block_header> database_api_impl::get_block_header(
            uint32_t block_num, bool with_witness_signature )const
{
   auto result = _db.fetch_block_by_number(block_num);
   if(result)
      return maybe_signed_block_header( *result, with_witness_signature );

   if(block_num < _db.oldest_retained_block_num())
   {
      if(!_db.archive_tier_url().empty())
      {
         auto client = std::make_shared<http_archive_tier_client>(_db.archive_tier_url());
         auto fetch_result = client->fetch_block_by_number(block_num);
         if(fetch_result.found)
            return maybe_signed_block_header( fetch_result.value, with_witness_signature );
      }
      check_pruned(block_num);
   }
   return {};
}

map<uint32_t, optional<maybe_signed_block_header>> database_api::get_block_header_batch(
            const vector<uint32_t>& block_nums, const optional<bool>& with_witness_signatures )const
{
   bool with_signatures = ( with_witness_signatures.valid() && *with_witness_signatures );
   return my->get_block_header_batch( block_nums, with_signatures );
}

map<uint32_t, optional<maybe_signed_block_header>> database_api_impl::get_block_header_batch(
            const vector<uint32_t>& block_nums, bool with_witness_signatures )const
{
   map<uint32_t, optional<maybe_signed_block_header>> results;
   for (const uint32_t block_num : block_nums)
   {
      results[block_num] = get_block_header( block_num, with_witness_signatures );
   }
   return results;
}

optional<signed_block> database_api::get_block(uint32_t block_num)const
{
   return my->get_block( block_num );
}

optional<signed_block> database_api_impl::get_block(uint32_t block_num)const
{
   auto result = _db.fetch_block_by_number(block_num);
   if(result)
      return result;

   if(block_num < _db.oldest_retained_block_num())
   {
      if(!_db.archive_tier_url().empty())
      {
         auto client = std::make_shared<http_archive_tier_client>(_db.archive_tier_url());
         auto fetch_result = client->fetch_block_by_number(block_num);
         if(fetch_result.found)
            return fetch_result.value;
      }
      check_pruned(block_num);
   }
   return {};
}

processed_transaction database_api::get_transaction( uint32_t block_num, uint32_t trx_in_block )const
{
   return my->get_transaction( block_num, trx_in_block );
}

optional<signed_transaction> database_api::get_recent_transaction_by_id( const transaction_id_type& id )const
{
   try {
      return my->_db.get_recent_transaction( id );
   } catch ( ... ) {
      return optional<signed_transaction>();
   }
}

processed_transaction database_api_impl::get_transaction(uint32_t block_num, uint32_t trx_num)const
{
   auto opt_block = _db.fetch_block_by_number(block_num);
   if(!opt_block && block_num < _db.oldest_retained_block_num() && !_db.archive_tier_url().empty())
   {
      auto client = std::make_shared<http_archive_tier_client>(_db.archive_tier_url());
      auto fetch_result = client->fetch_block_by_number(block_num);
      if(fetch_result.found)
         opt_block = fetch_result.value;
   }
   if(!opt_block)
      check_pruned(block_num);
   FC_ASSERT( opt_block );
   FC_ASSERT( opt_block->transactions.size() > trx_num );
   return opt_block->transactions[trx_num];
}

void database_api_impl::check_pruned( uint32_t block_num ) const
{
   if( block_num < _db.oldest_retained_block_num() )
   {
      if( !_db.archive_tier_url().empty() )
      {
         FC_THROW_EXCEPTION( fc::key_not_found_exception,
                             "block ${n} pruned below oldest trusted pin ${p}; try archive tier at ${url}",
                             ("n", block_num)("p", _db.oldest_trusted_pin())("url", _db.archive_tier_url()) );
      }
      FC_THROW_EXCEPTION( fc::key_not_found_exception,
                          "block ${n} pruned below oldest trusted pin ${p}",
                          ("n", block_num)("p", _db.oldest_trusted_pin()) );
   }
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Globals                                                          //
//                                                                  //
//////////////////////////////////////////////////////////////////////

chain_property_object database_api::get_chain_properties()const
{
   return my->get_chain_properties();
}

chain_property_object database_api_impl::get_chain_properties()const
{
   return _db.get(chain_property_id_type());
}

global_property_object database_api::get_global_properties()const
{
   return my->get_global_properties();
}

global_property_object database_api_impl::get_global_properties()const
{
   return _db.get(global_property_id_type());
}

fc::variant_object database_api::get_config()const
{
   return my->get_config();
}

fc::variant_object database_api_impl::get_config()const
{
   return graphene::chain::get_config();
}

chain_id_type database_api::get_chain_id()const
{
   return my->get_chain_id();
}

fc::variant_object database_api::get_node_health()const
{
   return my->get_node_health();
}

chain_id_type database_api_impl::get_chain_id()const
{
   return _db.get_chain_id();
}

fc::variant_object database_api_impl::get_node_health()const
{
   fc::mutable_variant_object result;
   result["dual_verification_required"] = fc::dual_verification_required();
   result["dual_verification_available"] = fc::dual_verification_available();
   result["verifier_disagreement_count"] = (uint64_t)fc::pq_verifier_disagreement_count;
   return result;
}

dynamic_global_property_object database_api::get_dynamic_global_properties()const
{
   return my->get_dynamic_global_properties();
}

dynamic_global_property_object database_api_impl::get_dynamic_global_properties()const
{
   return _db.get(dynamic_global_property_id_type());
}

object_id_type database_api::get_next_object_id( uint8_t space_id, uint8_t type_id,
                                                 bool with_pending_transactions )const
{
   return my->get_next_object_id( space_id, type_id, with_pending_transactions );
}

object_id_type database_api_impl::get_next_object_id( uint8_t space_id, uint8_t type_id,
                                                      bool with_pending_transactions )const
{
   if( with_pending_transactions )
      return _db.get_index( space_id, type_id ).get_next_id();

   FC_ASSERT( next_object_ids_index, "api_helper_indexes plugin is not enabled on this server." );

   return next_object_ids_index->get_next_id( space_id, type_id );
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Keys                                                             //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<flat_set<account_id_type>> database_api::get_key_references( vector<public_key_type> key )const
{
   return my->get_key_references( key );
}

/**
 *  @return all accounts that referr to the key or account id in their owner or active authorities.
 */
vector<flat_set<account_id_type>> database_api_impl::get_key_references( vector<public_key_type> keys )const
{
   // api_helper_indexes plugin is required for accessing the secondary index
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto configured_limit = _app_options->api_limit_get_key_references;
   FC_ASSERT( keys.size() <= configured_limit,
              "Number of querying keys can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& idx = _db.get_index_type<account_index>();
   const auto& aidx = dynamic_cast<const base_primary_index&>(idx);
   const auto& refs = aidx.get_secondary_index<graphene::chain::account_member_index>();

   vector< flat_set<account_id_type> > final_result;
   final_result.reserve(keys.size());

   for( auto& key : keys )
   {
      // BTS-PQ-1 / WP-C6: Only secp256k1 keys (variant tag 0) can be converted
      // to PTS addresses for account lookups. PQ key variants (ML-DSA-87,
      // SLH-DSA, SHA-256 commitment) are skipped — they cannot be mapped to
      // legacy address-based account references.
      flat_set<account_id_type> result;

      if( key.which() == 0 )
      {
         address a1( pts_address(static_cast<fc::ecc::public_key>(key), false) ); // version = 56 (default)
         address a2( pts_address(static_cast<fc::ecc::public_key>(key), true) ); // version = 56 (default)
         address a3( pts_address(static_cast<fc::ecc::public_key>(key), false, 0)  );
         address a4( pts_address(static_cast<fc::ecc::public_key>(key), true, 0)  );
         address a5( key );

         for( auto& a : {a1,a2,a3,a4,a5} )
         {
             auto itr = refs.account_to_address_memberships.find(a);
             if( itr != refs.account_to_address_memberships.end() )
             {
                result.reserve( result.size() + itr->second.size() );
                for( auto item : itr->second )
                {
                   result.insert(item);
                }
             }
         }
      }

      auto itr = refs.account_to_key_memberships.find(key);
      if( itr != refs.account_to_key_memberships.end() )
      {
         result.reserve( result.size() + itr->second.size() );
         for( auto item : itr->second ) result.insert(item);
      }
      final_result.emplace_back( std::move(result) );
   }

   return final_result;
}

vector<flat_set<account_id_type>> database_api::get_key_references_pq( vector<protocol::pq_public_key_type> keys )const
{
   return my->get_key_references_pq( keys );
}

/**
 *  @return all accounts that refer to the key in their owner or active authorities
 *          (PQ keys) or as memo key.
 */
vector<flat_set<account_id_type>> database_api_impl::get_key_references_pq( vector<protocol::pq_public_key_type> keys )const
{
   // api_helper_indexes plugin is required for accessing the secondary index
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto configured_limit = _app_options->api_limit_get_key_references;
   FC_ASSERT( keys.size() <= configured_limit,
              "Number of querying keys can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& idx = _db.get_index_type<account_index>();
   const auto& aidx = dynamic_cast<const base_primary_index&>(idx);
   const auto& refs = aidx.get_secondary_index<graphene::chain::account_member_index>();

   vector< flat_set<account_id_type> > final_result;
   final_result.reserve(keys.size());

   for( auto& key : keys )
   {
      // PQ keys are indexed by their SHA-256 hash in account_to_pq_key_hash_memberships
      flat_set<account_id_type> result;

      // Compute SHA-256 hash of the PQ public key using pq_key_id() = SHA-256(tag || data)
      // per Spec F.1, consistent with account_object indexing.
      fc::sha256 key_hash = key.key_id();
      std::string key_hash_str = key_hash.str();

      auto itr = refs.account_to_pq_key_hash_memberships.find( key_hash_str );
      if( itr != refs.account_to_pq_key_hash_memberships.end() )
      {
         result.reserve( result.size() + itr->second.size() );
         for( auto item : itr->second )
            result.insert( item );
      }

      final_result.emplace_back( std::move( result ) );
   }

   return final_result;
}

bool database_api::is_public_key_registered(string public_key) const
{
    return my->is_public_key_registered(public_key);
}

bool database_api_impl::is_public_key_registered(string public_key) const
{
    // Short-circuit
    if (public_key.empty()) {
        return false;
    }

    // Search among all keys using an existing map of *current* account keys
    public_key_type key;
    try {
        key = public_key_type(public_key);
    } catch ( ... ) {
        // An invalid public key was detected
        return false;
    }

   // api_helper_indexes plugin is required for accessing the secondary index
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

    const auto& idx = _db.get_index_type<account_index>();
    const auto& aidx = dynamic_cast<const base_primary_index&>(idx);
    const auto& refs = aidx.get_secondary_index<graphene::chain::account_member_index>();
    auto itr = refs.account_to_key_memberships.find(key);
    bool is_known = itr != refs.account_to_key_memberships.end();

    return is_known;
}

vector<key_balance_object> database_api_impl::get_key_balances( const protocol::pq_key_hash_type& key_hash )const
{
   const auto& kbo_idx = _db.get_index_type<key_balance_index>();
   const auto& by_owner = kbo_idx.indices().get<graphene::chain::by_owner>();

   vector<key_balance_object> result;
   auto itr = by_owner.lower_bound( boost::make_tuple( key_hash, asset_id_type() ) );
   while( itr != by_owner.end() && itr->owner_hash == key_hash )
   {
      result.push_back( *itr );
      ++itr;
   }
   return result;
}

optional<account_id_type> database_api_impl::get_key_account( const protocol::pq_public_key_type& key )const
{
   // Look up which account has this PQ key in its owner or active authority,
   // using the account_member_index keyed by pq_public_key_type::key_id()
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto& idx = _db.get_index_type<account_index>();
   const auto& aidx = dynamic_cast<const base_primary_index&>(idx);
   const auto& refs = aidx.get_secondary_index<graphene::chain::account_member_index>();

   fc::sha256 key_hash = key.key_id();
   auto itr = refs.account_to_pq_key_hash_memberships.find( key_hash.str() );
   if( itr != refs.account_to_pq_key_hash_memberships.end() && !itr->second.empty() )
      return *itr->second.begin();
   return optional<account_id_type>();
}

vector<account_id_type> database_api_impl::list_key_accounts()const
{
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto& idx = _db.get_index_type<account_index>();
   const auto& aidx = dynamic_cast<const base_primary_index&>(idx);
   const auto& refs = aidx.get_secondary_index<graphene::chain::account_member_index>();

   set<account_id_type> result;
   for( const auto& entry : refs.account_to_pq_key_hash_memberships )
   {
      for( const auto& acct_id : entry.second )
         result.insert( acct_id );
   }
   return vector<account_id_type>( result.begin(), result.end() );
}

vector<key_balance_object> database_api::get_key_balances( const protocol::pq_key_hash_type& key_hash )const
{
   return my->get_key_balances( key_hash );
}

optional<account_id_type> database_api::get_key_account( const protocol::pq_public_key_type& key )const
{
   return my->get_key_account( key );
}

vector<account_id_type> database_api::list_key_accounts()const
{
   return my->list_key_accounts();
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Accounts                                                         //
//                                                                  //
//////////////////////////////////////////////////////////////////////

account_id_type database_api::get_account_id_from_string(const std::string& name_or_id)const
{
   return my->get_account_from_string( name_or_id )->get_id();
}

vector<optional<account_object>> database_api::get_accounts( const vector<std::string>& account_names_or_ids,
                                                             optional<bool> subscribe )const
{
   return my->get_accounts( account_names_or_ids, subscribe );
}

vector<optional<account_object>> database_api_impl::get_accounts( const vector<std::string>& account_names_or_ids,
                                                                  optional<bool> subscribe )const
{
   bool to_subscribe = get_whether_to_subscribe( subscribe );
   vector<optional<account_object>> result; result.reserve(account_names_or_ids.size());
   std::transform(account_names_or_ids.begin(), account_names_or_ids.end(), std::back_inserter(result),
                  [this,to_subscribe](std::string id_or_name) -> optional<account_object> {

      const account_object *account = get_account_from_string(id_or_name, false);
      if(account == nullptr)
         return {};
      if( to_subscribe )
         subscribe_to_item( account->id );
      return *account;
   });
   return result;
}

std::map<string, full_account, std::less<>> database_api::get_full_accounts( const vector<string>& names_or_ids,
                                                                             const optional<bool>& subscribe )const
{
   return my->get_full_accounts( names_or_ids, subscribe );
}

std::map<std::string, full_account, std::less<>> database_api_impl::get_full_accounts(
      const vector<std::string>& names_or_ids, const optional<bool>& subscribe )
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_full_accounts;
   FC_ASSERT( names_or_ids.size() <= configured_limit,
              "Number of querying accounts can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   bool to_subscribe = get_whether_to_subscribe( subscribe );

   // GOV-13: pack account objects under the current wire format when PQ
   // serialization is active, so pq_key_auths and other PQ-gated fields are
   // not dropped when the full_account is serialized for RPC responses.
   fc::raw::scoped_pq_format fmt(
      _db.is_pq_serialization_active()
         ? fc::raw::pq_format::current
         : fc::raw::pq_format::legacy );

   std::map<std::string, full_account, std::less<>> results;

   for (const std::string& account_name_or_id : names_or_ids)
   {
      const account_object* account = get_account_from_string(account_name_or_id, false);
      if( !account )
         continue;

      if( to_subscribe && _subscribed_accounts.size() < _app_options->api_limit_get_full_accounts_subscribe )
      {
         _subscribed_accounts.insert( account->get_id() );
         subscribe_to_item( account->id );
      }

      full_account acnt;
      acnt.account = *account;
      acnt.statistics = account->statistics(_db);
      acnt.registrar_name = account->registrar(_db).name;
      acnt.referrer_name = account->referrer(_db).name;
      acnt.lifetime_referrer_name = account->lifetime_referrer(_db).name;
      acnt.votes = lookup_vote_ids( vector<vote_id_type>( account->options.votes.begin(),
                                                          account->options.votes.end() ) );

      if (account->cashback_vb)
      {
         acnt.cashback_balance = account->cashback_balance(_db);
      }

      size_t api_limit_get_full_accounts_lists = static_cast<size_t>(
                _app_options->api_limit_get_full_accounts_lists );

      // Add the account's proposals (if the data is available)
      if( _app_options && _app_options->has_api_helper_indexes_plugin )
      {
         const auto& proposal_idx = _db.get_index_type< primary_index< proposal_index > >();
         const auto& proposals_by_account = proposal_idx.get_secondary_index<
                                                  graphene::chain::required_approval_index>();

         auto required_approvals_itr = proposals_by_account._account_to_proposals.find( account->get_id() );
         if( required_approvals_itr != proposals_by_account._account_to_proposals.end() )
         {
            acnt.proposals.reserve( std::min(required_approvals_itr->second.size(),
                                             api_limit_get_full_accounts_lists) );
            for( auto proposal_id : required_approvals_itr->second )
            {
               if(acnt.proposals.size() >= api_limit_get_full_accounts_lists) {
                  acnt.more_data_available.proposals = true;
                  break;
               }
               acnt.proposals.push_back(proposal_id(_db));
            }
         }
      }

      // Add the account's balances
      const auto& balances = _db.get_index_type< primary_index< account_balance_index > >().
            get_secondary_index< balances_by_account_index >().get_account_balances( account->get_id() );
      for( const auto& balance : balances )
      {
         if(acnt.balances.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.balances = true;
            break;
         }
         acnt.balances.emplace_back(*balance.second);
      }

      // Add the account's vesting balances
      auto vesting_range = _db.get_index_type<vesting_balance_index>().indices().get<by_account>()
                              .equal_range(account->get_id());
      for(auto itr = vesting_range.first; itr != vesting_range.second; ++itr)
      {
         if(acnt.vesting_balances.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.vesting_balances = true;
            break;
         }
         acnt.vesting_balances.emplace_back(*itr);
      }

      // Add the account's orders
      auto order_range = _db.get_index_type<limit_order_index>().indices().get<by_account>()
                            .equal_range(account->get_id());
      for(auto itr = order_range.first; itr != order_range.second; ++itr)
      {
         if(acnt.limit_orders.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.limit_orders = true;
            break;
         }
         acnt.limit_orders.emplace_back(*itr);
      }
      auto call_range = _db.get_index_type<call_order_index>().indices().get<by_account>()
                           .equal_range(account->get_id());
      for(auto itr = call_range.first; itr != call_range.second; ++itr)
      {
         if(acnt.call_orders.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.call_orders = true;
            break;
         }
         acnt.call_orders.emplace_back(*itr);
      }
      auto settle_range = _db.get_index_type<force_settlement_index>().indices().get<by_account>()
                             .equal_range(account->get_id());
      for(auto itr = settle_range.first; itr != settle_range.second; ++itr)
      {
         if(acnt.settle_orders.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.settle_orders = true;
            break;
         }
         acnt.settle_orders.emplace_back(*itr);
      }

      // get assets issued by user
      auto asset_range = _db.get_index_type<asset_index>().indices().get<by_issuer>().equal_range(account->get_id());
      for(auto itr = asset_range.first; itr != asset_range.second; ++itr)
      {
         if(acnt.assets.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.assets = true;
            break;
         }
         acnt.assets.emplace_back(itr->get_id());
      }

      // get withdraws permissions
      auto withdraw_indices = _db.get_index_type<withdraw_permission_index>().indices();
      auto withdraw_from_range = withdraw_indices.get<by_from>().equal_range(account->get_id());
      for(auto itr = withdraw_from_range.first; itr != withdraw_from_range.second; ++itr)
      {
         if(acnt.withdraws_from.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.withdraws_from = true;
            break;
         }
         acnt.withdraws_from.emplace_back(*itr);
      }
      auto withdraw_authorized_range = withdraw_indices.get<by_authorized>().equal_range(account->get_id());
      for(auto itr = withdraw_authorized_range.first; itr != withdraw_authorized_range.second; ++itr)
      {
         if(acnt.withdraws_to.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.withdraws_to = true;
            break;
         }
         acnt.withdraws_to.emplace_back(*itr);
      }

      // get htlcs
      auto htlc_from_range = _db.get_index_type<htlc_index>().indices().get<by_from_id>()
                                .equal_range(account->get_id());
      for(auto itr = htlc_from_range.first; itr != htlc_from_range.second; ++itr)
      {
         if(acnt.htlcs_from.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.htlcs_from = true;
            break;
         }
         acnt.htlcs_from.emplace_back(*itr);
      }
      auto htlc_to_range = _db.get_index_type<htlc_index>().indices().get<by_to_id>().equal_range(account->get_id());
      for(auto itr = htlc_to_range.first; itr != htlc_to_range.second; ++itr)
      {
         if(acnt.htlcs_to.size() >= api_limit_get_full_accounts_lists) {
            acnt.more_data_available.htlcs_to = true;
            break;
         }
         acnt.htlcs_to.emplace_back(*itr);
      }

      results[account_name_or_id] = acnt;
   }
   return results;
}

vector<account_statistics_object> database_api::get_top_voters(uint32_t limit)const
{
   return my->get_top_voters( limit );
}

vector<account_statistics_object> database_api_impl::get_top_voters(uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_top_voters;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<account_statistics_object> result;

   auto last_vote_tally_time = _db.get_dynamic_global_properties().last_vote_tally_time;
   const auto& idx = _db.get_index_type<account_stats_index>().indices().get<by_voting_power_active>();

   for(auto itr = idx.begin(); result.size() < limit && itr != idx.end() && itr->vote_tally_time >= last_vote_tally_time; ++itr)
   {
      result.emplace_back(*itr);
   }

   return result;
}

optional<account_object> database_api::get_account_by_name( string name )const
{
   return my->get_account_by_name( name );
}

optional<account_object> database_api_impl::get_account_by_name( string name )const
{
   const auto& idx = _db.get_index_type<account_index>().indices().get<by_name>();
   auto itr = idx.find(name);
   if (itr != idx.end())
      return *itr;
   return optional<account_object>();
}

vector<account_id_type> database_api::get_account_references( const std::string account_id_or_name )const
{
   return my->get_account_references( account_id_or_name );
}

vector<account_id_type> database_api_impl::get_account_references( const std::string account_id_or_name )const
{
   // api_helper_indexes plugin is required for accessing the secondary index
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto& idx = _db.get_index_type<account_index>();
   const auto& aidx = dynamic_cast<const base_primary_index&>(idx);
   const auto& refs = aidx.get_secondary_index<graphene::chain::account_member_index>();
   const account_id_type account_id = get_account_from_string(account_id_or_name)->get_id();
   auto itr = refs.account_to_account_memberships.find(account_id);
   vector<account_id_type> result;

   if( itr != refs.account_to_account_memberships.end() )
   {
      result.reserve( itr->second.size() );
      for( auto item : itr->second ) result.push_back(item);
   }
   return result;
}

vector<optional<account_object>> database_api::lookup_account_names(const vector<string>& account_names)const
{
   return my->lookup_account_names( account_names );
}

vector<optional<account_object>> database_api_impl::lookup_account_names(const vector<string>& account_names)const
{
   return get_accounts( account_names, false );
}

map<string, account_id_type, std::less<>> database_api::lookup_accounts( const string& lower_bound_name,
                                                           uint32_t limit,
                                                           const optional<bool>& subscribe )const
{
   return my->lookup_accounts( lower_bound_name, limit, subscribe );
}

map<string, account_id_type, std::less<>> database_api_impl::lookup_accounts( const string& lower_bound_name,
                                                                uint32_t limit,
                                                                const optional<bool>& subscribe )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_lookup_accounts;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& accounts_by_name = _db.get_index_type<account_index>().indices().get<by_name>();
   map<string, account_id_type, std::less<>> result;

   if( limit == 0 ) // shortcut to save a database query
      return result;
   // In addition to the common auto-subscription rules, here we auto-subscribe if only look for one account
   bool to_subscribe = (limit == 1 && get_whether_to_subscribe( subscribe ));
   for( auto itr = accounts_by_name.lower_bound(lower_bound_name);
        limit > 0 && itr != accounts_by_name.end();
        ++itr, --limit )
   {
      result.insert(make_pair(itr->name, itr->get_id()));
      if( to_subscribe )
         subscribe_to_item( itr->id );
   }

   return result;
}

uint64_t database_api::get_account_count()const
{
   return my->get_account_count();
}

uint64_t database_api_impl::get_account_count()const
{
   return _db.get_index_type<account_index>().indices().size();
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Balances                                                         //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<asset> database_api::get_account_balances( const std::string& account_name_or_id,
                                                  const flat_set<asset_id_type>& assets )const
{
   return my->get_account_balances( account_name_or_id, assets );
}

vector<asset> database_api_impl::get_account_balances( const std::string& account_name_or_id,
                                                       const flat_set<asset_id_type>& assets )const
{
   const account_object* account = get_account_from_string(account_name_or_id);
   account_id_type acnt = account->get_id();
   vector<asset> result;
   if (assets.empty())
   {
      // if the caller passes in an empty list of assets, return balances for all assets the account owns
      const auto& balance_index = _db.get_index_type< primary_index< account_balance_index > >();
      const auto& balances = balance_index.get_secondary_index< balances_by_account_index >()
                                          .get_account_balances( acnt );
      for( const auto& balance : balances )
         result.push_back( balance.second->get_balance() );
   }
   else
   {
      result.reserve(assets.size());

      std::transform(assets.begin(), assets.end(), std::back_inserter(result),
                     [this, acnt](asset_id_type id) { return _db.get_balance(acnt, id); });
   }

   return result;
}

vector<asset> database_api::get_named_account_balances( const std::string& name,
                                                        const flat_set<asset_id_type>& assets )const
{
   return my->get_account_balances( name, assets );
}

vector<balance_object> database_api::get_balance_objects( const vector<address>& addrs )const
{
   return my->get_balance_objects( addrs );
}

vector<balance_object> database_api_impl::get_balance_objects( const vector<address>& addrs )const
{
   try
   {
      const auto& bal_idx = _db.get_index_type<balance_index>();
      const auto& by_owner_idx = bal_idx.indices().get<by_owner>();

      vector<balance_object> result;

      for( const auto& owner : addrs )
      {
         auto itr = by_owner_idx.lower_bound( boost::make_tuple( owner, asset_id_type(0) ) );
         while( itr != by_owner_idx.end() && itr->owner == owner )
         {
            result.push_back( *itr );
            ++itr;
         }
      }
      return result;
   }
   FC_CAPTURE_AND_RETHROW( (addrs) )
}

vector<asset> database_api::get_vested_balances( const vector<balance_id_type>& objs )const
{
   return my->get_vested_balances( objs );
}

vector<asset> database_api_impl::get_vested_balances( const vector<balance_id_type>& objs )const
{
   try
   {
      vector<asset> result;
      result.reserve( objs.size() );
      auto now = _db.head_block_time();
      for( auto obj : objs )
         result.push_back( obj(_db).available( now ) );
      return result;
   } FC_CAPTURE_AND_RETHROW( (objs) )
}

vector<vesting_balance_object> database_api::get_vesting_balances( const std::string account_id_or_name )const
{
   return my->get_vesting_balances( account_id_or_name );
}

vector<vesting_balance_object> database_api_impl::get_vesting_balances( const std::string account_id_or_name )const
{
   try
   {
      const account_id_type account_id = get_account_from_string(account_id_or_name)->get_id();
      vector<vesting_balance_object> result;
      auto vesting_range = _db.get_index_type<vesting_balance_index>().indices().get<by_account>()
                              .equal_range(account_id);
      std::for_each(vesting_range.first, vesting_range.second,
                    [&result](const vesting_balance_object& balance) {
                       result.emplace_back(balance);
                    });
      return result;
   }
   FC_CAPTURE_AND_RETHROW( (account_id_or_name) );
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Assets                                                           //
//                                                                  //
//////////////////////////////////////////////////////////////////////

asset_id_type database_api::get_asset_id_from_string(const std::string& symbol_or_id)const
{
   return my->get_asset_from_string( symbol_or_id )->get_id();
}

vector<optional<extended_asset_object>> database_api::get_assets(
      const vector<std::string>& asset_symbols_or_ids,
      optional<bool> subscribe )const
{
   return my->get_assets( asset_symbols_or_ids, subscribe );
}

vector<optional<extended_asset_object>> database_api_impl::get_assets(
      const vector<std::string>& asset_symbols_or_ids,
      optional<bool> subscribe )const
{
   bool to_subscribe = get_whether_to_subscribe( subscribe );
   vector<optional<extended_asset_object>> result; result.reserve(asset_symbols_or_ids.size());
   std::transform(asset_symbols_or_ids.begin(), asset_symbols_or_ids.end(), std::back_inserter(result),
                  [this,to_subscribe](std::string id_or_name) -> optional<extended_asset_object> {

      const asset_object* asset_obj = get_asset_from_string( id_or_name, false );
      if( asset_obj == nullptr )
         return {};
      if( to_subscribe )
         subscribe_to_item( asset_obj->id );
      return extend_asset( *asset_obj );
   });
   return result;
}

vector<extended_asset_object> database_api::list_assets(const string& lower_bound_symbol, uint32_t limit)const
{
   return my->list_assets( lower_bound_symbol, limit );
}

vector<extended_asset_object> database_api_impl::list_assets(const string& lower_bound_symbol, uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_assets;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& assets_by_symbol = _db.get_index_type<asset_index>().indices().get<by_symbol>();
   vector<extended_asset_object> result;
   result.reserve(limit);

   auto itr = assets_by_symbol.lower_bound(lower_bound_symbol);
   auto end = assets_by_symbol.end();
   for( ; limit > 0 && itr != end; ++itr, --limit )
      result.emplace_back( extend_asset( *itr ) );

   return result;
}

uint64_t database_api::get_asset_count()const
{
   return my->get_asset_count();
}

uint64_t database_api_impl::get_asset_count()const
{
   return _db.get_index_type<asset_index>().indices().size();
}

vector<extended_asset_object> database_api::get_assets_by_issuer(const std::string& issuer_name_or_id,
                                                                 asset_id_type start, uint32_t limit)const
{
   return my->get_assets_by_issuer(issuer_name_or_id, start, limit);
}

vector<extended_asset_object> database_api_impl::get_assets_by_issuer(const std::string& issuer_name_or_id,
                                                                      asset_id_type start, uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_assets;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<extended_asset_object> result;
   const account_id_type account = get_account_from_string(issuer_name_or_id)->get_id();
   const auto& asset_idx = _db.get_index_type<asset_index>().indices().get<by_issuer>();
   auto asset_index_end = asset_idx.end();
   auto asset_itr = asset_idx.lower_bound(boost::make_tuple(account, object_id_type(start)));
   while(asset_itr != asset_index_end && asset_itr->issuer == account && result.size() < limit)
   {
      result.emplace_back( extend_asset( *asset_itr ) );
      ++asset_itr;
   }
   return result;
}

vector<optional<extended_asset_object>> database_api::lookup_asset_symbols(
                                                         const vector<string>& symbols_or_ids )const
{
   return my->lookup_asset_symbols( symbols_or_ids );
}

vector<optional<extended_asset_object>> database_api_impl::lookup_asset_symbols(
                                                         const vector<string>& symbols_or_ids )const
{
   return get_assets( symbols_or_ids, false );
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Markets / feeds                                                  //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<limit_order_object> database_api::get_limit_orders(std::string a, std::string b, uint32_t limit)const
{
   return my->get_limit_orders( a, b, limit );
}

vector<limit_order_object> database_api_impl::get_limit_orders( const std::string& a, const std::string& b,
                                                                uint32_t limit )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_limit_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const asset_id_type asset_a_id = get_asset_from_string(a)->get_id();
   const asset_id_type asset_b_id = get_asset_from_string(b)->get_id();

   return get_limit_orders(asset_a_id, asset_b_id, limit);
}

vector<limit_order_object> database_api::get_limit_orders_by_account( const string& account_name_or_id,
                              const optional<uint32_t>& limit, const optional<limit_order_id_type>& start_id )
{
   return my->get_limit_orders_by_account( account_name_or_id, limit, start_id );
}

vector<limit_order_object> database_api_impl::get_limit_orders_by_account( const string& account_name_or_id,
                              const optional<uint32_t>& olimit, const optional<limit_order_id_type>& ostart_id )
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_limit_orders_by_account;
   uint32_t limit = olimit.valid() ? *olimit : configured_limit;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<limit_order_object> results;

   const account_object* account = get_account_from_string(account_name_or_id);
   if (account == nullptr)
      return results;

   limit_order_id_type start_order_id = ostart_id.valid() ? *ostart_id : limit_order_id_type();
   object_id_type start_id { start_order_id };

   const auto& index_by_account = _db.get_index_type<limit_order_index>().indices().get<by_account>();
   auto lower_itr = index_by_account.lower_bound( std::make_tuple( account->get_id(), start_id ) );
   auto upper_itr = index_by_account.upper_bound( account->get_id() );

   results.reserve( limit );
   uint32_t count = 0;
   for ( ; lower_itr != upper_itr && count < limit; ++lower_itr, ++count)
   {
      const limit_order_object &order = *lower_itr;
      results.emplace_back(order);
   }

   return results;
}

vector<limit_order_object> database_api::get_account_limit_orders(
                              const string& account_name_or_id, const string &base, const string &quote,
                              uint32_t limit, optional<limit_order_id_type> ostart_id, optional<price> ostart_price )
{
   return my->get_account_limit_orders( account_name_or_id, base, quote, limit, ostart_id, ostart_price );
}

vector<limit_order_object> database_api_impl::get_account_limit_orders(
                              const string& account_name_or_id, const string &base, const string &quote,
                              uint32_t limit, optional<limit_order_id_type> ostart_id, optional<price> ostart_price )
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_account_limit_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<limit_order_object>   results;
   uint32_t                     count = 0;

   const account_object* account = get_account_from_string(account_name_or_id);
   if (account == nullptr)
      return results;

   auto assets = lookup_asset_symbols( {base, quote} );
   FC_ASSERT( assets[0], "Invalid base asset symbol: ${s}", ("s",base) );
   FC_ASSERT( assets[1], "Invalid quote asset symbol: ${s}", ("s",quote) );

   auto base_id = assets[0]->get_id();
   auto quote_id = assets[1]->get_id();

   if (ostart_price.valid()) {
      FC_ASSERT(ostart_price->base.asset_id == base_id, "Base asset inconsistent with start price");
      FC_ASSERT(ostart_price->quote.asset_id == quote_id, "Quote asset inconsistent with start price");
   }

   const auto& index_by_account = _db.get_index_type<limit_order_index>().indices().get<by_account_price>();
   limit_order_multi_index_type::index<by_account_price>::type::const_iterator lower_itr;
   limit_order_multi_index_type::index<by_account_price>::type::const_iterator upper_itr;

   // if both order_id and price are invalid, query the first page
   if ( !ostart_id.valid() && !ostart_price.valid() )
   {
      lower_itr = index_by_account.lower_bound(std::make_tuple(account->get_id(), price::max(base_id, quote_id)));
   }
   else if ( ostart_id.valid() )
   {
      object_id_type start_id { *ostart_id };
      // in case of the order been deleted during page querying
      const limit_order_object *p_loo = _db.find(*ostart_id);

      if ( !p_loo )
      {
         if ( ostart_price.valid() )
         {
            lower_itr = index_by_account.lower_bound(std::make_tuple(account->get_id(), *ostart_price, start_id));
         }
         else
         {
            // start order id been deleted, yet not provided price either
            FC_THROW("Order id invalid (maybe just been canceled?), and start price not provided");
         }
      }
      else
      {
         const limit_order_object &loo = *p_loo;

         // in case of the order not belongs to specified account or market
         FC_ASSERT(loo.sell_price.base.asset_id == base_id, "Order base asset inconsistent");
         FC_ASSERT(loo.sell_price.quote.asset_id == quote_id, "Order quote asset inconsistent with order");
         FC_ASSERT(loo.seller == account->get_id(), "Order not owned by specified account");

         lower_itr = index_by_account.lower_bound(std::make_tuple(account->get_id(), loo.sell_price, start_id));
      }
   }
   else
   {
      // if reach here start_price must be valid
      lower_itr = index_by_account.lower_bound(std::make_tuple(account->get_id(), *ostart_price));
   }

   upper_itr = index_by_account.upper_bound(std::make_tuple(account->get_id(), price::min(base_id, quote_id)));

   // Add the account's orders
   for ( ; lower_itr != upper_itr && count < limit; ++lower_itr, ++count)
   {
      const limit_order_object &order = *lower_itr;
      results.emplace_back(order);
   }

   return results;
}

vector<call_order_object> database_api::get_call_orders(const std::string& a, uint32_t limit)const
{
   return my->get_call_orders( a, limit );
}

vector<call_order_object> database_api_impl::get_call_orders(const std::string& a, uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_call_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const asset_object* mia = get_asset_from_string(a);
   const auto& call_index = _db.get_index_type<call_order_index>().indices().get<by_collateral>();
   price index_price = price::min( mia->bitasset_data(_db).options.short_backing_asset, mia->get_id() );

   vector< call_order_object> result;
   auto itr_min = call_index.lower_bound(index_price);
   auto itr_max = call_index.upper_bound(index_price.max());
   while( itr_min != itr_max && result.size() < limit )
   {
      result.emplace_back(*itr_min);
      ++itr_min;
   }
   return result;
}

vector<call_order_object> database_api::get_call_orders_by_account(const std::string& account_name_or_id,
                                                                   asset_id_type start, uint32_t limit)const
{
   return my->get_call_orders_by_account( account_name_or_id, start, limit );
}

vector<call_order_object> database_api_impl::get_call_orders_by_account(const std::string& account_name_or_id,
                                                                        asset_id_type start, uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_call_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<call_order_object> result;
   const account_id_type account = get_account_from_string(account_name_or_id)->get_id();
   const auto& call_idx = _db.get_index_type<call_order_index>().indices().get<by_account>();
   auto call_index_end = call_idx.end();
   auto call_itr = call_idx.lower_bound(boost::make_tuple(account, start));
   while(call_itr != call_index_end && call_itr->borrower == account && result.size() < limit)
   {
      result.push_back(*call_itr);
      ++call_itr;
   }
   return result;
}

vector<force_settlement_object> database_api::get_settle_orders(const std::string& a, uint32_t limit)const
{
   return my->get_settle_orders( a, limit );
}

vector<force_settlement_object> database_api_impl::get_settle_orders(const std::string& a, uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_settle_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const asset_id_type asset_a_id = get_asset_from_string(a)->get_id();
   const auto& settle_index = _db.get_index_type<force_settlement_index>().indices().get<by_expiration>();
   const asset_object& mia = _db.get(asset_a_id);

   vector<force_settlement_object> result;
   auto itr_min = settle_index.lower_bound(mia.get_id());
   auto itr_max = settle_index.upper_bound(mia.get_id());
   while( itr_min != itr_max && result.size() < limit )
   {
      result.emplace_back(*itr_min);
      ++itr_min;
   }
   return result;
}

vector<force_settlement_object> database_api::get_settle_orders_by_account(
      const std::string& account_name_or_id,
      force_settlement_id_type start,
      uint32_t limit )const
{
   return my->get_settle_orders_by_account( account_name_or_id, start, limit);
}

vector<force_settlement_object> database_api_impl::get_settle_orders_by_account(
      const std::string& account_name_or_id,
      force_settlement_id_type start,
      uint32_t limit )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_settle_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<force_settlement_object> result;
   const account_id_type account = get_account_from_string(account_name_or_id)->get_id();
   const auto& settle_idx = _db.get_index_type<force_settlement_index>().indices().get<by_account>();
   auto settle_index_end = settle_idx.end();
   auto settle_itr = settle_idx.lower_bound(boost::make_tuple(account, object_id_type(start)));
   while(settle_itr != settle_index_end && settle_itr->owner == account && result.size() < limit)
   {
      result.push_back(*settle_itr);
      ++settle_itr;
   }
   return result;
}


vector<call_order_object> database_api::get_margin_positions( const std::string& account_name_or_id )const
{
   FC_ASSERT( my->_app_options, "Internal error" );
   return my->get_call_orders_by_account( account_name_or_id, asset_id_type(),
                                          my->_app_options->api_limit_get_call_orders );
}

vector<collateral_bid_object> database_api::get_collateral_bids( const std::string& asset,
                                                                 uint32_t limit, uint32_t start )const
{
   return my->get_collateral_bids( asset, limit, start );
}

vector<collateral_bid_object> database_api_impl::get_collateral_bids( const std::string& asset_id_or_symbol,
                                                                      uint32_t limit, uint32_t skip )const
{ try {
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_collateral_bids;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const asset_object& swan = *get_asset_from_string(asset_id_or_symbol);
   FC_ASSERT( swan.is_market_issued(), "Asset is not a MPA" );
   const asset_id_type asset_id = swan.get_id();
   const auto& idx = _db.get_index_type<collateral_bid_index>().indices().get<by_price>();
   auto itr = idx.lower_bound( asset_id );
   auto end = idx.upper_bound( asset_id );
   vector<collateral_bid_object> result;
   while( skip > 0 && itr != end ) { ++itr; --skip; }
   for( ; itr != end && limit > 0; ++itr, --limit )
   {
      result.push_back(*itr);
   }
   return result;
} FC_CAPTURE_AND_RETHROW( (asset_id_or_symbol)(limit)(skip) ) }

void database_api::subscribe_to_market( std::function<void(const variant&)> callback,
                                        const std::string& a, const std::string& b )
{
   my->subscribe_to_market( callback, a, b );
}

void database_api_impl::subscribe_to_market( std::function<void(const variant&)> callback,
                                             const std::string& a, const std::string& b )
{
   auto asset_a_id = get_asset_from_string(a)->get_id();
   auto asset_b_id = get_asset_from_string(b)->get_id();

   if(asset_a_id > asset_b_id) std::swap(asset_a_id,asset_b_id);
   FC_ASSERT(asset_a_id != asset_b_id);
   _market_subscriptions[ std::make_pair(asset_a_id,asset_b_id) ] = callback;
}

void database_api::unsubscribe_from_market(const std::string& a, const std::string& b)
{
   my->unsubscribe_from_market( a, b );
}

void database_api_impl::unsubscribe_from_market(const std::string& a, const std::string& b)
{
   auto asset_a_id = get_asset_from_string(a)->get_id();
   auto asset_b_id = get_asset_from_string(b)->get_id();

   if(a > b) std::swap(asset_a_id,asset_b_id);
   FC_ASSERT(asset_a_id != asset_b_id);
   _market_subscriptions.erase(std::make_pair(asset_a_id,asset_b_id));
}

market_ticker database_api::get_ticker( const string& base, const string& quote )const
{
    return my->get_ticker( base, quote );
}

market_ticker database_api_impl::get_ticker( const string& base, const string& quote, bool skip_order_book )const
{
   FC_ASSERT( _app_options && _app_options->has_market_history_plugin, "Market history plugin is not enabled." );

   const auto assets = lookup_asset_symbols( {base, quote} );

   FC_ASSERT( assets[0], "Invalid base asset symbol: ${s}", ("s",base) );
   FC_ASSERT( assets[1], "Invalid quote asset symbol: ${s}", ("s",quote) );

   auto base_id = assets[0]->get_id();
   auto quote_id = assets[1]->get_id();
   if( base_id > quote_id ) std::swap( base_id, quote_id );
   const auto& ticker_idx = _db.get_index_type<market_ticker_index>().indices().get<by_market>();
   auto itr = ticker_idx.find( std::make_tuple( base_id, quote_id ) );
   const fc::time_point_sec now = _db.head_block_time();
   if( itr != ticker_idx.end() )
   {
      order_book orders;
      if (!skip_order_book)
      {
         orders = get_order_book(assets[0]->symbol, assets[1]->symbol, 1);
      }
      return market_ticker(*itr, now, *assets[0], *assets[1], orders);
   }
   // if no ticker is found for this market we return an empty ticker
   market_ticker empty_result(now, *assets[0], *assets[1]);
   return empty_result;
}

market_volume database_api::get_24_volume( const string& base, const string& quote )const
{
    return my->get_24_volume( base, quote );
}

market_volume database_api_impl::get_24_volume( const string& base, const string& quote )const
{
   const auto& ticker = get_ticker( base, quote, true );

   market_volume result;
   result.time = ticker.time;
   result.base = ticker.base;
   result.quote = ticker.quote;
   result.base_volume = ticker.base_volume;
   result.quote_volume = ticker.quote_volume;

   return result;
}

order_book database_api::get_order_book( const string& base, const string& quote, uint32_t limit )const
{
   return my->get_order_book( base, quote, limit );
}

order_book database_api_impl::get_order_book( const string& base, const string& quote, uint32_t limit )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_order_book;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   order_book result( base, quote );

   auto assets = lookup_asset_symbols( {base, quote} );
   FC_ASSERT( assets[0], "Invalid base asset symbol: ${s}", ("s",base) );
   FC_ASSERT( assets[1], "Invalid quote asset symbol: ${s}", ("s",quote) );

   auto base_id = assets[0]->get_id();
   auto quote_id = assets[1]->get_id();
   auto orders = get_limit_orders( base_id, quote_id, limit );

   for( const auto& o : orders )
   {
      auto order_price = price_to_string( o.sell_price, *assets[0], *assets[1] );
      if( o.sell_price.base.asset_id == base_id )
      {
         auto quote_amt = assets[1]->amount_to_string( share_type( fc::uint128_t( o.for_sale.value )
                                                              * o.sell_price.quote.amount.value
                                                              / o.sell_price.base.amount.value ) );
         auto base_amt = assets[0]->amount_to_string( o.for_sale );
         result.bids.emplace_back( order_price, quote_amt, base_amt, o.get_id(),
                                   o.seller, o.seller(_db).name, o.expiration );
      }
      else
      {
         auto quote_amt = assets[1]->amount_to_string( o.for_sale );
         auto base_amt = assets[0]->amount_to_string( share_type( fc::uint128_t( o.for_sale.value )
                                                             * o.sell_price.quote.amount.value
                                                             / o.sell_price.base.amount.value ) );
         result.asks.emplace_back( order_price, quote_amt, base_amt, o.get_id(),
                                   o.seller, o.seller(_db).name, o.expiration );
      }
   }

   return result;
}

vector<market_ticker> database_api::get_top_markets(uint32_t limit)const
{
   return my->get_top_markets(limit);
}

vector<market_ticker> database_api_impl::get_top_markets(uint32_t limit)const
{
   FC_ASSERT( _app_options && _app_options->has_market_history_plugin, "Market history plugin is not enabled." );

   const auto configured_limit = _app_options->api_limit_get_top_markets;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& volume_idx = _db.get_index_type<market_ticker_index>().indices().get<by_volume>();
   auto itr = volume_idx.rbegin();
   vector<market_ticker> result;
   result.reserve(limit);
   const fc::time_point_sec now = _db.head_block_time();

   while( itr != volume_idx.rend() && result.size() < limit)
   {
      const asset_object base = itr->base(_db);
      const asset_object quote = itr->quote(_db);
      order_book orders;
      orders = get_order_book(base.symbol, quote.symbol, 1);

      result.emplace_back(market_ticker(*itr, now, base, quote, orders));
      ++itr;
   }
   return result;
}

vector<market_trade> database_api::get_trade_history( const string& base,
                                                      const string& quote,
                                                      fc::time_point_sec start,
                                                      fc::time_point_sec stop,
                                                      uint32_t limit )const
{
   return my->get_trade_history( base, quote, start, stop, limit );
}

vector<market_trade> database_api_impl::get_trade_history( const string& base,
                                                           const string& quote,
                                                           fc::time_point_sec start,
                                                           fc::time_point_sec stop,
                                                           uint32_t limit )const
{
   FC_ASSERT( _app_options && _app_options->has_market_history_plugin, "Market history plugin is not enabled." );

   const auto configured_limit = _app_options->api_limit_get_trade_history;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   // P-6: refuse to serve market history below the pruning horizon
   if( _db.pruning_enabled() )
   {
      uint32_t horizon = _db.oldest_retained_block_num();
      if( auto blk = _db.fetch_block_by_number( horizon ) )
         if( stop < blk->timestamp )
            FC_THROW_EXCEPTION( fc::key_not_found_exception,
                                "market history below oldest trusted pin ${p} (requested time ${t}, horizon time ${ht})",
                                ("p", horizon)("t", stop)("ht", blk->timestamp) );
   }

   auto assets = lookup_asset_symbols( {base, quote} );
   FC_ASSERT( assets[0], "Invalid base asset symbol: ${s}", ("s",base) );
   FC_ASSERT( assets[1], "Invalid quote asset symbol: ${s}", ("s",quote) );

   auto base_id = assets[0]->get_id();
   auto quote_id = assets[1]->get_id();

   if( base_id > quote_id ) std::swap( base_id, quote_id );

   if ( start.sec_since_epoch() == 0 )
      start = fc::time_point_sec( fc::time_point::now() );

   uint32_t count = 0;
   const auto& history_idx = _db.get_index_type<market_history::history_index>().indices().get<by_market_time>();
   auto itr = history_idx.lower_bound( std::make_tuple( base_id, quote_id, start ) );
   vector<market_trade> result;

   while( itr != history_idx.end() && count < limit
          && !( itr->key.base != base_id || itr->key.quote != quote_id || itr->time < stop ) )
   {
      {
         market_trade trade;

         if( assets[0]->id == itr->op.receives.asset_id )
         {
            trade.amount = assets[1]->amount_to_string( itr->op.pays );
            trade.value = assets[0]->amount_to_string( itr->op.receives );
         }
         else
         {
            trade.amount = assets[1]->amount_to_string( itr->op.receives );
            trade.value = assets[0]->amount_to_string( itr->op.pays );
         }

         trade.date = itr->time;
         trade.price = price_to_string( itr->op.fill_price, *assets[0], *assets[1] );

         if( itr->op.is_maker )
         {
            trade.sequence = -itr->key.sequence;
            trade.side1_account_id = itr->op.account_id;
            if(itr->op.receives.asset_id == assets[0]->id)
               trade.type = "sell";
            else
               trade.type = "buy";
         }
         else
            trade.side2_account_id = itr->op.account_id;

         auto next_itr = std::next(itr);
         // Trades are usually tracked in each direction, exception: for global settlement only one side is recorded
         if( next_itr != history_idx.end() && next_itr->key.base == base_id && next_itr->key.quote == quote_id
             && next_itr->time == itr->time && next_itr->op.is_maker != itr->op.is_maker )
         {  // next_itr now could be the other direction // FIXME not 100% sure
            if( next_itr->op.is_maker )
            {
               trade.sequence = -next_itr->key.sequence;
               trade.side1_account_id = next_itr->op.account_id;
               if(next_itr->op.receives.asset_id == assets[0]->id)
                  trade.type = "sell";
               else
                  trade.type = "buy";
            }
            else
               trade.side2_account_id = next_itr->op.account_id;
            // skip the other direction
            itr = next_itr;
         }

         result.push_back( trade );
         ++count;
      }

      ++itr;
   }

   return result;
}

vector<market_trade> database_api::get_trade_history_by_sequence(
                                                      const string& base,
                                                      const string& quote,
                                                      int64_t start,
                                                      fc::time_point_sec stop,
                                                      uint32_t limit )const
{
   return my->get_trade_history_by_sequence( base, quote, start, stop, limit );
}

vector<market_trade> database_api_impl::get_trade_history_by_sequence(
                                                           const string& base,
                                                           const string& quote,
                                                           int64_t start,
                                                           fc::time_point_sec stop,
                                                           uint32_t limit )const
{
   FC_ASSERT( _app_options && _app_options->has_market_history_plugin, "Market history plugin is not enabled." );

   const auto configured_limit = _app_options->api_limit_get_trade_history_by_sequence;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   // P-6: refuse to serve market history below the pruning horizon
   if( _db.pruning_enabled() )
   {
      uint32_t horizon = _db.oldest_retained_block_num();
      if( auto blk = _db.fetch_block_by_number( horizon ) )
         if( stop < blk->timestamp )
            FC_THROW_EXCEPTION( fc::key_not_found_exception,
                                "market history below oldest trusted pin ${p} (requested time ${t}, horizon time ${ht})",
                                ("p", horizon)("t", stop)("ht", blk->timestamp) );
   }

   FC_ASSERT( start >= 0 );
   int64_t start_seq = -start;

   auto assets = lookup_asset_symbols( {base, quote} );
   FC_ASSERT( assets[0], "Invalid base asset symbol: ${s}", ("s",base) );
   FC_ASSERT( assets[1], "Invalid quote asset symbol: ${s}", ("s",quote) );

   auto base_id = assets[0]->get_id();
   auto quote_id = assets[1]->get_id();

   if( base_id > quote_id ) std::swap( base_id, quote_id );
   const auto& history_idx = _db.get_index_type<graphene::market_history::history_index>().indices().get<by_key>();
   history_key hkey;
   hkey.base = base_id;
   hkey.quote = quote_id;
   hkey.sequence = start_seq;

   uint32_t count = 0;
   auto itr = history_idx.lower_bound( hkey );
   vector<market_trade> result;

   while( itr != history_idx.end() && count < limit
          && !( itr->key.base != base_id || itr->key.quote != quote_id || itr->time < stop ) )
   {
      if( itr->key.sequence == start_seq ) // found the key, should skip this and the other direction if found
      {
         auto next_itr = std::next(itr);
         if( next_itr != history_idx.end() && next_itr->key.base == base_id && next_itr->key.quote == quote_id
             && next_itr->time == itr->time && next_itr->op.is_maker != itr->op.is_maker )
         {  // next_itr now could be the other direction // FIXME not 100% sure
            // skip the other direction
            itr = next_itr;
         }
      }
      else
      {
         market_trade trade;

         if( assets[0]->id == itr->op.receives.asset_id )
         {
            trade.amount = assets[1]->amount_to_string( itr->op.pays );
            trade.value = assets[0]->amount_to_string( itr->op.receives );
         }
         else
         {
            trade.amount = assets[1]->amount_to_string( itr->op.receives );
            trade.value = assets[0]->amount_to_string( itr->op.pays );
         }

         trade.date = itr->time;
         trade.price = price_to_string( itr->op.fill_price, *assets[0], *assets[1] );

         if( itr->op.is_maker )
         {
            trade.sequence = -itr->key.sequence;
            trade.side1_account_id = itr->op.account_id;
            if(itr->op.receives.asset_id == assets[0]->id)
               trade.type = "sell";
            else
               trade.type = "buy";
         }
         else
            trade.side2_account_id = itr->op.account_id;

         auto next_itr = std::next(itr);
         // Trades are usually tracked in each direction, exception: for global settlement only one side is recorded
         if( next_itr != history_idx.end() && next_itr->key.base == base_id && next_itr->key.quote == quote_id
             && next_itr->time == itr->time && next_itr->op.is_maker != itr->op.is_maker )
         {  // next_itr now could be the other direction // FIXME not 100% sure
            if( next_itr->op.is_maker )
            {
               trade.sequence = -next_itr->key.sequence;
               trade.side1_account_id = next_itr->op.account_id;
               if(next_itr->op.receives.asset_id == assets[0]->id)
                  trade.type = "sell";
               else
                  trade.type = "buy";
            }
            else
               trade.side2_account_id = next_itr->op.account_id;
            // skip the other direction
            itr = next_itr;
         }

         result.push_back( trade );
         ++count;
      }

      ++itr;
   }

   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Liquidity pools                                                  //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<extended_liquidity_pool_object> database_api::list_liquidity_pools(
            const optional<uint32_t>& limit,
            const optional<liquidity_pool_id_type>& start_id,
            const optional<bool>& with_statistics )const
{
   return my->get_liquidity_pools_by_asset_x<by_id>(
            limit,
            start_id,
            with_statistics );
}

vector<extended_liquidity_pool_object> database_api::get_liquidity_pools_by_asset_a(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<liquidity_pool_id_type>& start_id,
            const optional<bool>& with_statistics )const
{
   asset_id_type asset_id = my->get_asset_from_string(asset_symbol_or_id)->get_id();
   return my->get_liquidity_pools_by_asset_x<by_asset_a>(
            limit,
            start_id,
            with_statistics,
            asset_id );
}

vector<extended_liquidity_pool_object> database_api::get_liquidity_pools_by_asset_b(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<liquidity_pool_id_type>& start_id,
            const optional<bool>& with_statistics )const
{
   asset_id_type asset_id = my->get_asset_from_string(asset_symbol_or_id)->get_id();
   return my->get_liquidity_pools_by_asset_x<by_asset_b>(
            limit,
            start_id,
            with_statistics,
            asset_id );
}

vector<extended_liquidity_pool_object> database_api::get_liquidity_pools_by_one_asset(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<liquidity_pool_id_type>& start_id,
            const optional<bool>& with_statistics )const
{
   return my->get_liquidity_pools_by_one_asset(
            asset_symbol_or_id,
            limit,
            start_id,
            with_statistics );
}

vector<extended_liquidity_pool_object> database_api_impl::get_liquidity_pools_by_one_asset(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& olimit,
            const optional<liquidity_pool_id_type>& ostart_id,
            const optional<bool>& with_statistics )const
{
   // api_helper_indexes plugin is required for accessing the secondary index
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto configured_limit = _app_options->api_limit_get_liquidity_pools;
   uint32_t limit = olimit.valid() ? *olimit : configured_limit;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   asset_id_type aid = get_asset_from_string(asset_symbol_or_id)->get_id();

   FC_ASSERT( asset_in_liquidity_pools_index, "Internal error" );
   const auto& pools = asset_in_liquidity_pools_index->get_liquidity_pools_by_asset( aid );

   liquidity_pool_id_type start_id = ostart_id.valid() ? *ostart_id : liquidity_pool_id_type();

   auto itr = pools.lower_bound( start_id );

   bool with_stats = ( with_statistics.valid() && *with_statistics );

   vector<extended_liquidity_pool_object> results;

   results.reserve( limit );
   while( itr != pools.end() && results.size() < limit )
   {
      results.emplace_back( extend_liquidity_pool( (*itr)(_db), with_stats ) );
      ++itr;
   }

   return results;
}

vector<extended_liquidity_pool_object> database_api::get_liquidity_pools_by_both_assets(
            const std::string& asset_symbol_or_id_a,
            const std::string& asset_symbol_or_id_b,
            const optional<uint32_t>& limit,
            const optional<liquidity_pool_id_type>& start_id,
            const optional<bool>& with_statistics )const
{
   asset_id_type asset_id_a = my->get_asset_from_string(asset_symbol_or_id_a)->get_id();
   asset_id_type asset_id_b = my->get_asset_from_string(asset_symbol_or_id_b)->get_id();
   if( asset_id_a > asset_id_b )
      std::swap( asset_id_a, asset_id_b );
   return my->get_liquidity_pools_by_asset_x<by_asset_ab>(
            limit,
            start_id,
            with_statistics,
            asset_id_a,
            asset_id_b );
}

vector<optional<extended_liquidity_pool_object>> database_api::get_liquidity_pools(
            const vector<liquidity_pool_id_type>& ids,
            const optional<bool>& subscribe,
            const optional<bool>& with_statistics )const
{
   return my->get_liquidity_pools(
            ids,
            subscribe,
            with_statistics );
}

vector<optional<extended_liquidity_pool_object>> database_api_impl::get_liquidity_pools(
            const vector<liquidity_pool_id_type>& ids,
            const optional<bool>& subscribe,
            const optional<bool>& with_statistics )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_liquidity_pools;
   FC_ASSERT( ids.size() <= configured_limit,
              "size of the querying list can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   bool with_stats = ( with_statistics.valid() && *with_statistics );

   bool to_subscribe = get_whether_to_subscribe( subscribe );
   vector<optional<extended_liquidity_pool_object>> result; result.reserve(ids.size());
   std::transform(ids.begin(), ids.end(), std::back_inserter(result),
                  [this,to_subscribe,with_stats](liquidity_pool_id_type id)
                     -> optional<extended_liquidity_pool_object> {

      if(auto o = _db.find(id))
      {
         auto ext_obj = extend_liquidity_pool( *o, with_stats );
         if( to_subscribe )
         {
            subscribe_to_item( id );
            if( ext_obj.statistics.valid() )
               subscribe_to_item( ext_obj.statistics->id );
         }
         return ext_obj;
      }
      return {};
   });
   return result;
}

vector<optional<extended_liquidity_pool_object>> database_api::get_liquidity_pools_by_share_asset(
            const vector<std::string>& asset_symbols_or_ids,
            const optional<bool>& subscribe,
            const optional<bool>& with_statistics )const
{
   return my->get_liquidity_pools_by_share_asset(
            asset_symbols_or_ids,
            subscribe,
            with_statistics );
}

vector<optional<extended_liquidity_pool_object>> database_api_impl::get_liquidity_pools_by_share_asset(
            const vector<std::string>& asset_symbols_or_ids,
            const optional<bool>& subscribe,
            const optional<bool>& with_statistics )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_liquidity_pools;
   FC_ASSERT( asset_symbols_or_ids.size() <= configured_limit,
              "size of the querying list can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   bool with_stats = ( with_statistics.valid() && *with_statistics );

   bool to_subscribe = get_whether_to_subscribe( subscribe );
   vector<optional<extended_liquidity_pool_object>> result; result.reserve(asset_symbols_or_ids.size());
   std::transform(asset_symbols_or_ids.begin(), asset_symbols_or_ids.end(), std::back_inserter(result),
                  [this,to_subscribe,with_stats](std::string id_or_name) -> optional<extended_liquidity_pool_object> {

      const asset_object* asset_obj = get_asset_from_string( id_or_name, false );
      if( asset_obj == nullptr || !asset_obj->is_liquidity_pool_share_asset() )
         return {};
      const liquidity_pool_object& lp_obj = (*asset_obj->for_liquidity_pool)(_db);
      auto ext_obj = extend_liquidity_pool( lp_obj, with_stats );
      if( to_subscribe )
      {
         subscribe_to_item( lp_obj.id );
         if( ext_obj.statistics.valid() )
            subscribe_to_item( ext_obj.statistics->id );
      }
      return ext_obj;
   });
   return result;
}

vector<extended_liquidity_pool_object> database_api::get_liquidity_pools_by_owner(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<asset_id_type>& start_id,
            const optional<bool>& with_statistics )const
{
   return my->get_liquidity_pools_by_owner(
            account_name_or_id,
            limit,
            start_id,
            with_statistics );
}

vector<extended_liquidity_pool_object> database_api_impl::get_liquidity_pools_by_owner(
            const std::string& account_name_or_id,
            const optional<uint32_t>& olimit,
            const optional<asset_id_type>& ostart_id,
            const optional<bool>& with_statistics )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_liquidity_pools;
   uint32_t limit = olimit.valid() ? *olimit : configured_limit;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   bool with_stats = ( with_statistics.valid() && *with_statistics );

   vector<extended_liquidity_pool_object> results;

   account_id_type owner = get_account_from_string(account_name_or_id)->get_id();

   asset_id_type start_asset_id = ostart_id.valid() ? *ostart_id : asset_id_type();
   object_id_type start_id { start_asset_id };

   // get assets owned by account
   const auto& idx = _db.get_index_type<asset_index>().indices().get<by_issuer>();
   auto lower_itr = idx.lower_bound( std::make_tuple( owner, start_id ) );
   auto upper_itr = idx.upper_bound( owner );

   results.reserve( limit );
   for ( ; lower_itr != upper_itr && results.size() < limit; ++lower_itr )
   {
      const asset_object& asset_obj = *lower_itr;
      if( !asset_obj.is_liquidity_pool_share_asset() ) // TODO improve performance
         continue;
      results.emplace_back( extend_liquidity_pool( (*asset_obj.for_liquidity_pool)(_db), with_stats ) );
   }

   return results;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// SameT Funds                                                      //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<samet_fund_object> database_api::list_samet_funds(
            const optional<uint32_t>& limit,
            const optional<samet_fund_id_type>& start_id )const
{
   const auto& idx = my->_db.get_index_type<samet_fund_index>().indices().get<by_id>();
   return my->get_objects_by_x< samet_fund_object,
                                samet_fund_id_type
                               >( &application_options::api_limit_get_samet_funds,
                                  idx, limit, start_id );
}

vector<samet_fund_object> database_api::get_samet_funds_by_owner(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<samet_fund_id_type>& start_id )const
{
   account_id_type owner = my->get_account_from_string(account_name_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<samet_fund_index>().indices().get<by_owner>();
   return my->get_objects_by_x< samet_fund_object,
                                samet_fund_id_type
                               >( &application_options::api_limit_get_samet_funds,
                                  idx, limit, start_id, owner );
}

vector<samet_fund_object> database_api::get_samet_funds_by_asset(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<samet_fund_id_type>& start_id )const
{
   asset_id_type asset_type = my->get_asset_from_string(asset_symbol_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<samet_fund_index>().indices().get<by_asset_type>();
   return my->get_objects_by_x< samet_fund_object,
                                samet_fund_id_type
                               >( &application_options::api_limit_get_samet_funds,
                                  idx, limit, start_id, asset_type );
}


//////////////////////////////////////////////////////////////////////
//                                                                  //
// Credit offers and credit deals                                   //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<credit_offer_object> database_api::list_credit_offers(
            const optional<uint32_t>& limit,
            const optional<credit_offer_id_type>& start_id )const
{
   const auto& idx = my->_db.get_index_type<credit_offer_index>().indices().get<by_id>();
   return my->get_objects_by_x< credit_offer_object,
                                credit_offer_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id );
}

vector<credit_offer_object> database_api::get_credit_offers_by_owner(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<credit_offer_id_type>& start_id )const
{
   account_id_type owner = my->get_account_from_string(account_name_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<credit_offer_index>().indices().get<by_owner>();
   return my->get_objects_by_x< credit_offer_object,
                                credit_offer_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, owner );
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Oracles                                                          //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<optional<oracle_object>> database_api::get_oracles(
            const vector<oracle_id_type>& oracle_ids )const
{
   const auto& idx = my->_db.get_index_type<oracle_index>().indices().get<by_id>();
   vector<optional<oracle_object>> result;
   result.reserve( oracle_ids.size() );
   // An unknown id yields an empty slot rather than an error: callers batch ids, and one bad
   // one should not discard the whole answer.
   std::transform( oracle_ids.begin(), oracle_ids.end(), std::back_inserter(result),
                   [&idx]( oracle_id_type id ) -> optional<oracle_object> {
      auto itr = idx.find( object_id_type( id ) );
      if( itr == idx.end() )
         return {};
      return *itr;
   } );
   return result;
}

optional<oracle_object> database_api::get_oracle_by_name( const string& name )const
{
   const auto& idx = my->_db.get_index_type<oracle_index>().indices().get<by_oracle_name>();
   auto itr = idx.find( name );
   if( itr == idx.end() )
      return {};
   return *itr;
}

vector<oracle_object> database_api::list_oracles(
            const optional<uint32_t>& limit,
            const optional<oracle_id_type>& start_id )const
{
   const auto& idx = my->_db.get_index_type<oracle_index>().indices().get<by_id>();
   return my->get_objects_by_x< oracle_object,
                                oracle_id_type
                               >( &application_options::api_limit_get_oracles,
                                  idx, limit, start_id );
}

vector<oracle_object> database_api::get_oracles_by_owner(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<oracle_id_type>& start_id )const
{
   account_id_type owner = my->get_account_from_string(account_name_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<oracle_index>().indices().get<by_owner>();
   return my->get_objects_by_x< oracle_object,
                                oracle_id_type
                               >( &application_options::api_limit_get_oracles,
                                  idx, limit, start_id, owner );
}

vector<optional<reference_asset_object>> database_api::get_reference_assets(
            const vector<reference_asset_id_type>& reference_ids )const
{
   const auto& idx = my->_db.get_index_type<reference_asset_index>().indices().get<by_id>();
   vector<optional<reference_asset_object>> result;
   result.reserve( reference_ids.size() );
   std::transform( reference_ids.begin(), reference_ids.end(), std::back_inserter(result),
                   [&idx]( reference_asset_id_type id ) -> optional<reference_asset_object> {
      auto itr = idx.find( object_id_type( id ) );
      if( itr == idx.end() )
         return {};
      return *itr;
   } );
   return result;
}

optional<reference_asset_object> database_api::get_reference_asset_by_symbol(
            const string& symbol )const
{
   const auto& idx = my->_db.get_index_type<reference_asset_index>().indices().get<by_reference_symbol>();
   auto itr = idx.find( symbol );
   if( itr == idx.end() )
      return {};
   return *itr;
}

vector<credit_offer_object> database_api::get_credit_offers_by_asset(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<credit_offer_id_type>& start_id )const
{
   asset_id_type asset_type = my->get_asset_from_string(asset_symbol_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<credit_offer_index>().indices().get<by_asset_type>();
   return my->get_objects_by_x< credit_offer_object,
                                credit_offer_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, asset_type );
}

vector<credit_deal_object> database_api::list_credit_deals(
            const optional<uint32_t>& limit,
            const optional<credit_deal_id_type>& start_id )const
{
   const auto& idx = my->_db.get_index_type<credit_deal_index>().indices().get<by_id>();
   return my->get_objects_by_x< credit_deal_object,
                                credit_deal_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id );
}

vector<credit_deal_object> database_api::get_credit_deals_by_offer_id(
            const credit_offer_id_type& offer_id,
            const optional<uint32_t>& limit,
            const optional<credit_deal_id_type>& start_id )const
{
   const auto& idx = my->_db.get_index_type<credit_deal_index>().indices().get<by_offer_id>();
   return my->get_objects_by_x< credit_deal_object,
                                credit_deal_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, offer_id );
}

vector<credit_deal_object> database_api::get_credit_deals_by_offer_owner(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<credit_deal_id_type>& start_id )const
{
   account_id_type owner = my->get_account_from_string(account_name_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<credit_deal_index>().indices().get<by_offer_owner>();
   return my->get_objects_by_x< credit_deal_object,
                                credit_deal_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, owner );
}

vector<credit_deal_object> database_api::get_credit_deals_by_borrower(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<credit_deal_id_type>& start_id )const
{
   account_id_type borrower = my->get_account_from_string(account_name_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<credit_deal_index>().indices().get<by_borrower>();
   return my->get_objects_by_x< credit_deal_object,
                                credit_deal_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, borrower );
}

vector<credit_deal_object> database_api::get_credit_deals_by_debt_asset(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<credit_deal_id_type>& start_id )const
{
   asset_id_type asset_type = my->get_asset_from_string(asset_symbol_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<credit_deal_index>().indices().get<by_debt_asset>();
   return my->get_objects_by_x< credit_deal_object,
                                credit_deal_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, asset_type );
}

vector<credit_deal_object> database_api::get_credit_deals_by_collateral_asset(
            const std::string& asset_symbol_or_id,
            const optional<uint32_t>& limit,
            const optional<credit_deal_id_type>& start_id )const
{
   asset_id_type asset_type = my->get_asset_from_string(asset_symbol_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<credit_deal_index>().indices().get<by_collateral_asset>();
   return my->get_objects_by_x< credit_deal_object,
                                credit_deal_id_type
                               >( &application_options::api_limit_get_credit_offers,
                                  idx, limit, start_id, asset_type );
}


//////////////////////////////////////////////////////////////////////
//                                                                  //
// Witnesses                                                        //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<optional<witness_object>> database_api::get_witnesses(const vector<witness_id_type>& witness_ids)const
{
   return my->get_witnesses( witness_ids );
}

vector<optional<witness_object>> database_api_impl::get_witnesses(const vector<witness_id_type>& witness_ids)const
{
   vector<optional<witness_object>> result; result.reserve(witness_ids.size());
   std::transform(witness_ids.begin(), witness_ids.end(), std::back_inserter(result),
                  [this](witness_id_type id) -> optional<witness_object> {
      if(auto o = _db.find(id))
         return *o;
      return {};
   });
   return result;
}

fc::optional<witness_object> database_api::get_witness_by_account(const std::string& account_id_or_name)const
{
   return my->get_witness_by_account( account_id_or_name );
}

fc::optional<witness_object> database_api_impl::get_witness_by_account(const std::string& account_id_or_name) const
{
   const auto& idx = _db.get_index_type<witness_index>().indices().get<by_account>();
   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto itr = idx.find(account);
   if( itr != idx.end() )
      return *itr;
   return {};
}

map<string, witness_id_type, std::less<>> database_api::lookup_witness_accounts( const string& lower_bound_name,
                                                                                 uint32_t limit )const
{
   return my->lookup_witness_accounts( lower_bound_name, limit );
}

map<string, witness_id_type, std::less<>> database_api_impl::lookup_witness_accounts( const string& lower_bound_name,
                                                                                      uint32_t limit )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_lookup_witness_accounts;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& witnesses_by_id = _db.get_index_type<witness_index>().indices().get<by_id>();

   // we want to order witnesses by account name, but that name is in the account object
   // so the witness_index doesn't have a quick way to access it.
   // get all the names and look them all up, sort them, then figure out what
   // records to return.  This could be optimized, but we expect the
   // number of witnesses to be few and the frequency of calls to be rare
   // TODO optimize
   std::map<std::string, witness_id_type, std::less<>> witnesses_by_account_name;
   for (const witness_object& witness : witnesses_by_id)
       if (auto account_iter = _db.find(witness.witness_account))
           if (account_iter->name >= lower_bound_name) // we can ignore anything below lower_bound_name
               witnesses_by_account_name.insert(std::make_pair(account_iter->name, witness.get_id()));

   auto end_iter = witnesses_by_account_name.begin();
   while( end_iter != witnesses_by_account_name.end() && limit > 0 )
   {
      ++end_iter;
      --limit;
   }
   witnesses_by_account_name.erase(end_iter, witnesses_by_account_name.end());
   return witnesses_by_account_name;
}

uint64_t database_api::get_witness_count()const
{
   return my->get_witness_count();
}

uint64_t database_api_impl::get_witness_count()const
{
   return _db.get_index_type<witness_index>().indices().size();
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Committee members                                                //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<optional<committee_member_object>> database_api::get_committee_members(
                                             const vector<committee_member_id_type>& committee_member_ids )const
{
   return my->get_committee_members( committee_member_ids );
}

vector<optional<committee_member_object>> database_api_impl::get_committee_members(
                                             const vector<committee_member_id_type>& committee_member_ids )const
{
   vector<optional<committee_member_object>> result; result.reserve(committee_member_ids.size());
   std::transform(committee_member_ids.begin(), committee_member_ids.end(), std::back_inserter(result),
                  [this](committee_member_id_type id) -> optional<committee_member_object> {
      if(auto o = _db.find(id))
         return *o;
      return {};
   });
   return result;
}

fc::optional<committee_member_object> database_api::get_committee_member_by_account(
                                         const std::string& account_id_or_name )const
{
   return my->get_committee_member_by_account( account_id_or_name );
}

fc::optional<committee_member_object> database_api_impl::get_committee_member_by_account(
                                         const std::string& account_id_or_name )const
{
   const auto& idx = _db.get_index_type<committee_member_index>().indices().get<by_account>();
   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto itr = idx.find(account);
   if( itr != idx.end() )
      return *itr;
   return {};
}

map<string, committee_member_id_type, std::less<>> database_api::lookup_committee_member_accounts(
                                         const string& lower_bound_name, uint32_t limit )const
{
   return my->lookup_committee_member_accounts( lower_bound_name, limit );
}

map<string, committee_member_id_type, std::less<>> database_api_impl::lookup_committee_member_accounts(
                                         const string& lower_bound_name, uint32_t limit )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_lookup_committee_member_accounts;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& committee_members_by_id = _db.get_index_type<committee_member_index>().indices().get<by_id>();

   // we want to order committee_members by account name, but that name is in the account object
   // so the committee_member_index doesn't have a quick way to access it.
   // get all the names and look them all up, sort them, then figure out what
   // records to return.  This could be optimized, but we expect the
   // number of committee_members to be few and the frequency of calls to be rare
   // TODO optimize
   std::map<std::string, committee_member_id_type, std::less<>> committee_members_by_account_name;
   for (const committee_member_object& committee_member : committee_members_by_id)
      if (auto account_iter = _db.find(committee_member.committee_member_account))
         if (account_iter->name >= lower_bound_name) // we can ignore anything below lower_bound_name
            committee_members_by_account_name.insert(std::make_pair(account_iter->name, committee_member.get_id()));

   auto end_iter = committee_members_by_account_name.begin();
   while( end_iter != committee_members_by_account_name.end() && limit > 0 )
   {
      ++end_iter;
      --limit;
   }
   committee_members_by_account_name.erase(end_iter, committee_members_by_account_name.end());
   return committee_members_by_account_name;
}

uint64_t database_api::get_committee_count()const
{
    return my->get_committee_count();
}

uint64_t database_api_impl::get_committee_count()const
{
    return _db.get_index_type<committee_member_index>().indices().size();
}


//////////////////////////////////////////////////////////////////////
//                                                                  //
// Workers                                                          //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<worker_object> database_api::get_all_workers( const optional<bool>& is_expired )const
{
   return my->get_all_workers( is_expired );
}

vector<worker_object> database_api_impl::get_all_workers( const optional<bool>& is_expired )const
{
   vector<worker_object> result;

   if( !is_expired.valid() ) // query for all workers
   {
      const auto& workers_idx = _db.get_index_type<worker_index>().indices().get<by_id>();
      result.reserve( workers_idx.size() );
      for( const auto& w : workers_idx )
      {
         result.push_back( w );
      }
   }
   else // query for workers that are expired only or not expired only
   {
      const time_point_sec now = _db.head_block_time();
      const auto& workers_idx = _db.get_index_type<worker_index>().indices().get<by_end_date>();
      auto itr = *is_expired ? workers_idx.begin() : workers_idx.lower_bound( now );
      auto end = *is_expired ? workers_idx.upper_bound( now ) : workers_idx.end();
      for( ; itr != end; ++itr )
      {
         result.push_back( *itr );
      }
   }

   return result;
}

vector<worker_object> database_api::get_workers_by_account(const std::string& account_id_or_name)const
{
   return my->get_workers_by_account( account_id_or_name );
}

vector<worker_object> database_api_impl::get_workers_by_account(const std::string& account_id_or_name)const
{
   vector<worker_object> result;
   const auto& workers_idx = _db.get_index_type<worker_index>().indices().get<by_account>();

   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto range = workers_idx.equal_range(account);
   for(auto itr = range.first; itr != range.second; ++itr)
   {
      result.push_back( *itr );
   }
   return result;
}

uint64_t database_api::get_worker_count()const
{
    return my->get_worker_count();
}

uint64_t database_api_impl::get_worker_count()const
{
    return _db.get_index_type<worker_index>().indices().size();
}



//////////////////////////////////////////////////////////////////////
//                                                                  //
// Votes                                                            //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<variant> database_api::lookup_vote_ids( const vector<vote_id_type>& votes )const
{
   return my->lookup_vote_ids( votes );
}

vector<variant> database_api_impl::lookup_vote_ids( const vector<vote_id_type>& votes )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_lookup_vote_ids;
   FC_ASSERT( votes.size() <= configured_limit,
              "Number of querying votes can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& witness_idx = _db.get_index_type<witness_index>().indices().get<by_vote_id>();
   const auto& committee_idx = _db.get_index_type<committee_member_index>().indices().get<by_vote_id>();
   const auto& for_worker_idx = _db.get_index_type<worker_index>().indices().get<by_vote_for>();
   const auto& against_worker_idx = _db.get_index_type<worker_index>().indices().get<by_vote_against>();

   vector<variant> result;
   result.reserve( votes.size() );
   for( auto id : votes )
   {
      switch( id.type() )
      {
         case vote_id_type::committee:
         {
            auto itr = committee_idx.find( id );
            if( itr != committee_idx.end() )
               result.emplace_back( variant( *itr, 2 ) ); // Depth of committee_member_object is 1, add 1 to be safe
            else
               result.emplace_back( variant() );
            break;
         }
         case vote_id_type::witness:
         {
            auto itr = witness_idx.find( id );
            if( itr != witness_idx.end() )
               result.emplace_back( variant( *itr, 2 ) ); // Depth of witness_object is 1, add 1 here to be safe
            else
               result.emplace_back( variant() );
            break;
         }
         case vote_id_type::worker:
         {
            auto itr = for_worker_idx.find( id );
            if( itr != for_worker_idx.end() ) {
               result.emplace_back( variant( *itr, 4 ) ); // Depth of worker_object is 3, add 1 here to be safe.
                                                          // If we want to extract the balance object inside,
                                                          //   need to increase this value
            }
            else {
               auto itr = against_worker_idx.find( id );
               if( itr != against_worker_idx.end() ) {
                  result.emplace_back( variant( *itr, 4 ) ); // Depth of worker_object is 3, add 1 here to be safe.
                                                             // If we want to extract the balance object inside,
                                                             //   need to increase this value
               }
               else {
                  result.emplace_back( variant() );
               }
            }
            break;
         }
         case vote_id_type::VOTE_TYPE_COUNT: break; // supress unused enum value warnings
         default:
            FC_CAPTURE_AND_THROW( fc::out_of_range_exception, (id) );
      }
   }
   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Authority / validation                                           //
//                                                                  //
//////////////////////////////////////////////////////////////////////

std::string database_api::get_transaction_hex(const signed_transaction& trx)const
{
   return my->get_transaction_hex( trx );
}

std::string database_api_impl::get_transaction_hex(const signed_transaction& trx)const
{
   return fc::to_hex(fc::raw::pack(trx));
}

std::string database_api::get_transaction_hex_without_sig(
   const transaction &trx) const
{
   return my->get_transaction_hex_without_sig(trx);
}

std::string database_api_impl::get_transaction_hex_without_sig(
   const transaction &trx) const
{
   return fc::to_hex(fc::raw::pack(trx));
}

set<public_key_type> database_api::get_required_signatures( const signed_transaction& trx,
                                                            const flat_set<public_key_type>& available_keys )const
{
   return my->get_required_signatures( trx, available_keys );
}

set<public_key_type> database_api_impl::get_required_signatures( const signed_transaction& trx,
                                                            const flat_set<public_key_type>& available_keys )const
{
   auto chain_time = _db.head_block_time();
   bool allow_non_immediate_owner = ( chain_time >= HARDFORK_CORE_584_TIME );
   bool ignore_custom_op_reqd_auths = MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( chain_time );
   auto result = trx.get_required_signatures( _db.get_chain_id(),
                                       available_keys,
                                       [&]( account_id_type id ){ return &id(_db).active; },
                                       [&]( account_id_type id ){ return &id(_db).owner; },
                                       allow_non_immediate_owner,
                                       ignore_custom_op_reqd_auths,
                                       _db.get_global_properties().parameters.max_authority_depth );
   return result;
}

set<public_key_type> database_api::get_potential_signatures( const signed_transaction& trx )const
{
   return my->get_potential_signatures( trx );
}
set<address> database_api::get_potential_address_signatures( const signed_transaction& trx )const
{
   return my->get_potential_address_signatures( trx );
}

set<protocol::pq_public_key_type> database_api::get_required_signatures_pq(
      const signed_transaction& trx,
      const flat_set<protocol::pq_public_key_type>& available_pq_keys )const
{
   return my->get_required_signatures_pq( trx, available_pq_keys );
}

set<protocol::pq_public_key_type> database_api::get_potential_signatures_pq(
      const signed_transaction& trx )const
{
   return my->get_potential_signatures_pq( trx );
}

set<protocol::pq_public_key_type> database_api_impl::get_required_signatures_pq(
      const signed_transaction& trx,
      const flat_set<protocol::pq_public_key_type>& available_pq_keys )const
{
   auto chain_time = _db.head_block_time();
   bool allow_non_immediate_owner = ( chain_time >= HARDFORK_CORE_584_TIME );
   bool ignore_custom_op_reqd_auths = MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( chain_time );
   return trx.get_required_signatures_pq( _db.get_chain_id(),
                                          available_pq_keys,
                                          [&]( account_id_type id ){ return &id(_db).active; },
                                          [&]( account_id_type id ){ return &id(_db).owner; },
                                          allow_non_immediate_owner,
                                          ignore_custom_op_reqd_auths,
                                          _db.get_global_properties().parameters.max_authority_depth );
}

set<protocol::pq_public_key_type> database_api_impl::get_potential_signatures_pq(
      const signed_transaction& trx )const
{
   auto chain_time = _db.head_block_time();
   bool allow_non_immediate_owner = ( chain_time >= HARDFORK_CORE_584_TIME );
   bool ignore_custom_op_reqd_auths = MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( chain_time );
   return trx.get_potential_signatures_pq( [&]( account_id_type id ){ return &id(_db).active; },
                                           [&]( account_id_type id ){ return &id(_db).owner; },
                                           allow_non_immediate_owner,
                                           ignore_custom_op_reqd_auths );
}

set<public_key_type> database_api_impl::get_potential_signatures( const signed_transaction& trx )const
{
   auto chain_time = _db.head_block_time();
   bool allow_non_immediate_owner = ( chain_time >= HARDFORK_CORE_584_TIME );
   bool ignore_custom_op_reqd_auths = MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( chain_time );

   set<public_key_type> result;
   auto get_active = [this, &result]( account_id_type id ){
      const auto& auth = id( _db ).active;
      for( const auto& k : auth.get_keys() )
         result.insert( k );
      return &auth;
   };
   auto get_owner = [this, &result]( account_id_type id ){
      const auto& auth = id( _db ).owner;
      for( const auto& k : auth.get_keys() )
         result.insert( k );
      return &auth;
   };

   trx.get_required_signatures( _db.get_chain_id(),
                                flat_set<public_key_type>(),
                                get_active, get_owner,
                                allow_non_immediate_owner,
                                ignore_custom_op_reqd_auths,
                                _db.get_global_properties().parameters.max_authority_depth );

   // Insert keys in required "other" authories
   flat_set<account_id_type> required_active;
   flat_set<account_id_type> required_owner;
   vector<authority> other;
   trx.get_required_authorities( required_active, required_owner, other, ignore_custom_op_reqd_auths );
   for( const auto& auth : other )
      for( const auto& key : auth.get_keys() )
         result.insert( key );

   return result;
}

set<address> database_api_impl::get_potential_address_signatures( const signed_transaction& trx )const
{
   auto chain_time = _db.head_block_time();
   bool allow_non_immediate_owner = ( chain_time >= HARDFORK_CORE_584_TIME );
   bool ignore_custom_op_reqd_auths = MUST_IGNORE_CUSTOM_OP_REQD_AUTHS( chain_time );

   set<address> result;
   auto get_active = [this, &result]( account_id_type id ){
      const auto& auth = id( _db ).active;
      for( const auto& k : auth.get_addresses() )
         result.insert( k );
      return &auth;
   };
   auto get_owner = [this, &result]( account_id_type id ) {
      const auto& auth = id( _db ).owner;
      for (const auto& k : auth.get_addresses())
         result.insert( k );
      return &auth;
   };

   trx.get_required_signatures( _db.get_chain_id(),
                                flat_set<public_key_type>(),
                                get_active, get_owner,
                                allow_non_immediate_owner,
                                ignore_custom_op_reqd_auths,
                                _db.get_global_properties().parameters.max_authority_depth );
   return result;
}

bool database_api::verify_authority( const signed_transaction& trx )const
{
   return my->verify_authority( trx );
}

bool database_api_impl::verify_authority( const signed_transaction& trx )const
{
   bool allow_non_immediate_owner = ( _db.head_block_time() >= HARDFORK_CORE_584_TIME );

   // Build PQ signature store from transaction's PQ signatures so that
   // PQ-key authorities can be verified (Arena R3-API-03).
   const auto& chain_params = _db.get_global_properties().parameters;
   graphene::protocol::pq_signature_store pq_sigs(
       10000,  // max_count
       chain_params.get_maximum_signature_data_size(),  // max_bytes
       chain_params.get_disabled_pq_schemes()  // disabled PQ scheme tags
   );
   for( const auto& pq_sig : trx.pq_signatures.value )
      pq_sigs.add( pq_sig );

   trx.verify_authority( _db.get_chain_id(),
                         [this]( account_id_type id ){ return &id(_db).active; },
                         [this]( account_id_type id ){ return &id(_db).owner; },
                         [this]( account_id_type id, const operation& op, rejected_predicate_map* rejects ) {
                           return _db.get_viable_custom_authorities(id, op, rejects); },
                         allow_non_immediate_owner,
                         _db.get_global_properties().parameters.max_authority_depth,
                         GRAPHENE_MAX_SIG_CHECK_DEPTH,
                         &pq_sigs );
   return true;
}

bool database_api::verify_account_authority( const string& account_name_or_id,
                                             const flat_set<public_key_type>& signers )const
{
   return my->verify_account_authority( account_name_or_id, signers );
}

bool database_api::verify_account_authority_pq( const string& account_name_or_id,
                                                const flat_set<protocol::pq_public_key_type>& signers )const
{
   return my->verify_account_authority_pq( account_name_or_id, signers );
}

chain::pq_migration_stats database_api::get_pq_migration_stats()const
{
   return my->get_pq_migration_stats();
}

signed_transaction database_api::create_witness_pq( const string& owner_account,
                                                     const string& url,
                                                     const string& pq_signing_key,
                                                     bool broadcast )const
{
   return my->create_witness_pq( owner_account, url, pq_signing_key, broadcast );
}

signed_transaction database_api::update_witness_pq( const string& witness_name,
                                                     const string& url,
                                                     const string& pq_signing_key,
                                                     bool broadcast )const
{
   return my->update_witness_pq( witness_name, url, pq_signing_key, broadcast );
}

chain::pq_migration_stats database_api_impl::get_pq_migration_stats()const
{
   //------------------------------------------------------------------------------
   // R3-API-05: Rate limiting — reject rapid repeated calls to prevent DoS
   // via unbounded full-state scans on the API thread.
   //------------------------------------------------------------------------------
   fc::time_point_sec now = _db.head_block_time();
   if( now > _pq_migration_interval_start + PQ_MIGRATION_RATE_INTERVAL_SEC )
   {
      // New rate-limiting interval: reset counter
      _pq_migration_interval_start = now;
      _pq_migration_call_count = 0;
   }
   if( _pq_migration_call_count >= PQ_MIGRATION_MAX_CALLS_PER_INTERVAL )
   {
      FC_THROW_EXCEPTION( fc::assert_exception,
         "get_pq_migration_stats rate limit exceeded: max " +
         std::to_string(PQ_MIGRATION_MAX_CALLS_PER_INTERVAL) +
         " calls per " +
         std::to_string(PQ_MIGRATION_RATE_INTERVAL_SEC) + "s" );
   }
   _pq_migration_call_count++;

   //------------------------------------------------------------------------------
   // R3-API-05: Cache — return cached value if within TTL, avoiding per-RPC
   // O(N) scan of all accounts. Cache refreshed on maintenance sweep
   // (on_applied_block) or on first call after TTL expiry.
   //------------------------------------------------------------------------------
   if( now <= _pq_migration_cache_time + PQ_MIGRATION_CACHE_INTERVAL_SEC &&
       _pq_migration_cache_time != fc::time_point_sec() )
   {
      return _pq_migration_cache;
   }

   //------------------------------------------------------------------------------
   // R3-API-05: Recompute using account balances (core_in_balance) as value,
   // not key weights. Authority classification determines the class; balance
   // determines the "value" for Gate G2 migration accounting.
   //------------------------------------------------------------------------------
   chain::pq_migration_stats stats;

   const auto& account_idx = _db.get_index_type<account_index>().indices().get<by_id>();
   for( const auto& account : account_idx )
   {
      // Classify account once using active authority (primary authority for
      // most operations). Each account balance is counted exactly once.
      auto classification = chain::classify_authority( account.active );

      // R3-API-05: use account core balance as "value", not key weight
      share_type balance = _db.get_balance( account.get_id(), asset_id_type() ).amount;

      switch( classification.pq_class )
      {
         case chain::authority_pq_class::classical_only:
            stats.classical_only_count++;
            stats.classical_only_value += balance;
            break;
         case chain::authority_pq_class::mixed:
            stats.mixed_count++;
            stats.mixed_value += balance;
            break;
         case chain::authority_pq_class::pq_only:
            stats.pq_only_count++;
            stats.pq_only_value += balance;
            break;
         case chain::authority_pq_class::and_hybrid:
            stats.and_hybrid_count++;
            stats.and_hybrid_value += balance;
            break;
      }
   }

   stats.total_value = stats.classical_only_value + stats.mixed_value +
                       stats.pq_only_value + stats.and_hybrid_value;

   //------------------------------------------------------------------------------
   // Store result in cache for subsequent RPC calls within TTL.
   //------------------------------------------------------------------------------
   _pq_migration_cache = stats;
   _pq_migration_cache_time = now;

   return stats;
}

signed_transaction database_api_impl::create_witness_pq( const string& owner_account,
                                                          const string& url,
                                                          const string& pq_signing_key,
                                                          bool broadcast )const
{ try {
   const account_object* witness_account = get_account_from_string( owner_account, true );
   FC_ASSERT( witness_account, "No such account: '${a}'", ("a", owner_account) );

   // Reject if account is already a witness
   const account_id_type acct_id = account_id_type( witness_account->id );
   const auto& witness_by_account = _db.get_index_type<witness_index>().indices().get<by_account>();
   FC_ASSERT( witness_by_account.find( acct_id ) == witness_by_account.end(),
              "Account ${owner_account} is already a witness", ("owner_account", owner_account) );

   witness_create_operation witness_create_op;
   witness_create_op.witness_account = witness_account->id;
   witness_create_op.url = url;
   // Legacy block_signing_key left empty (frozen); PQ key is the authority
   if( !pq_signing_key.empty() )
      witness_create_op.new_pq_signing_key.value = pq_public_key_type::from_string( pq_signing_key );

   signed_transaction tx;
   tx.operations.push_back( witness_create_op );
   _db.get_global_properties().parameters.get_current_fees().set_fee( tx.operations.back() );
   tx.validate();

   return tx;
} FC_CAPTURE_AND_RETHROW( (owner_account)(url)(pq_signing_key)(broadcast) ) }

signed_transaction database_api_impl::update_witness_pq( const string& witness_name,
                                                          const string& url,
                                                          const string& pq_signing_key,
                                                          bool broadcast )const
{ try {
   fc::optional<witness_object> wit_opt = get_witness_by_account( witness_name );
   FC_ASSERT( wit_opt.valid(), "No such witness: '${w}'", ("w", witness_name) );
   const witness_object& wit = *wit_opt;
   const account_object* witness_account = _db.find( wit.witness_account );
   FC_ASSERT( witness_account, "No such account: '${a}'", ("a", wit.witness_account) );

   witness_update_operation witness_update_op;
   witness_update_op.witness = wit.id;
   witness_update_op.witness_account = witness_account->id;
   if( url != "" )
      witness_update_op.new_url = url;
   // Legacy new_signing_key left unchanged; PQ key is the authority
   if( !pq_signing_key.empty() )
      witness_update_op.new_pq_signing_key.value = pq_public_key_type::from_string( pq_signing_key );

   signed_transaction tx;
   tx.operations.push_back( witness_update_op );
   _db.get_global_properties().parameters.get_current_fees().set_fee( tx.operations.back() );
   tx.validate();

   return tx;
} FC_CAPTURE_AND_RETHROW( (witness_name)(url)(pq_signing_key)(broadcast) ) }

bool database_api_impl::verify_account_authority( const string& account_name_or_id,
      const flat_set<public_key_type>& keys )const
{
   // create a dummy transfer
   transfer_operation op;
   op.from = get_account_from_string(account_name_or_id)->get_id();
   std::vector<operation> ops;
   ops.emplace_back(op);

   try
   {
      graphene::chain::verify_authority( _db.get_chain_id(), ops, keys,
            [this]( account_id_type id ){ return &id(_db).active; },
            [this]( account_id_type id ){ return &id(_db).owner; },
            // Use a no-op lookup for custom authorities; we don't want it even if one does apply for our dummy op
            [](auto, auto, auto*) { return vector<authority>(); },
            true, MUST_IGNORE_CUSTOM_OP_REQD_AUTHS(_db.head_block_time()) );
   }
   catch (fc::exception& ex)
   {
      return false;
   }

   return true;
}

bool database_api_impl::verify_account_authority_pq( const string& account_name_or_id,
                                                     const flat_set<protocol::pq_public_key_type>& signers )const
{
   // Verify that the provided PQ public keys have sufficient weight in the
   // account's active or owner authority. This checks PQ key weights only;
   // for full cryptographic signature verification, use verify_authority()
   // on a signed transaction.

   const auto* acnt = get_account_from_string(account_name_or_id);
   const authority* auth = &acnt->active;

   uint32_t total_weight = 0;
   for( const auto& k : auth->pq_key_auths.value )
   {
      if( signers.find( k.first ) != signers.end() )
      {
         total_weight += k.second;
         if( total_weight >= auth->weight_threshold )
            return true;
      }
   }
   const authority* owner = &acnt->owner;
   total_weight = 0;
   for( const auto& k : owner->pq_key_auths.value )
   {
      if( signers.find( k.first ) != signers.end() )
      {
         total_weight += k.second;
         if( total_weight >= owner->weight_threshold )
            return true;
      }
   }
   return false;
}

processed_transaction database_api::validate_transaction( const signed_transaction& trx )const
{
   return my->validate_transaction( trx );
}

processed_transaction database_api_impl::validate_transaction( const signed_transaction& trx )const
{
   return _db.validate_transaction(trx);
}

vector< fc::variant > database_api::get_required_fees( const vector<operation>& ops,
                                                       const std::string& asset_id_or_symbol )const
{
   return my->get_required_fees( ops, asset_id_or_symbol );
}

/**
 * Container method for mutually recursive functions used to
 * implement get_required_fees() with potentially nested proposals.
 */
struct get_required_fees_helper
{
   get_required_fees_helper(
      const fee_schedule& _current_fee_schedule,
      const price& _core_exchange_rate,
      uint32_t _max_recursion
      )
      : current_fee_schedule(_current_fee_schedule),
        core_exchange_rate(_core_exchange_rate),
        max_recursion(_max_recursion)
   {}

   fc::variant set_op_fees( operation& op )
   {
      if( op.is_type<proposal_create_operation>() )
      {
         return set_proposal_create_op_fees( op );
      }
      else
      {
         asset fee = current_fee_schedule.set_fee( op, core_exchange_rate );
         fc::variant result;
         fc::to_variant( fee, result, GRAPHENE_NET_MAX_NESTED_OBJECTS );
         return result;
      }
   }

   fc::variant set_proposal_create_op_fees( operation& proposal_create_op )
   {
      proposal_create_operation& op = proposal_create_op.get<proposal_create_operation>();
      std::pair< asset, fc::variants > result;
      for( op_wrapper& prop_op : op.proposed_ops )
      {
         FC_ASSERT( current_recursion < max_recursion );
         ++current_recursion;
         result.second.push_back( set_op_fees( prop_op.op ) );
         --current_recursion;
      }
      // we need to do this on the boxed version, which is why we use
      // two mutually recursive functions instead of a visitor
      result.first = current_fee_schedule.set_fee( proposal_create_op, core_exchange_rate );
      fc::variant vresult;
      fc::to_variant( result, vresult, GRAPHENE_NET_MAX_NESTED_OBJECTS );
      return vresult;
   }

   const fee_schedule& current_fee_schedule;
   const price& core_exchange_rate;
   uint32_t max_recursion;
   uint32_t current_recursion = 0;
};

vector< fc::variant > database_api_impl::get_required_fees( const vector<operation>& ops,
                                                            const std::string& asset_id_or_symbol )const
{
   vector< operation > _ops = ops;
   //
   // we copy the ops because we need to mutate an operation to reliably
   // determine its fee, see #435
   //

   // AD-9-064 / API-03: Wrap fee computation in scoped_pq_format so PQ-gated
   // fields (authorities with pq_key_auths, signed_transaction with
   // pq_signatures) are serialized correctly when the chain is in PQ format.
   // Without this, PQ operations would have their PQ fields silently dropped
   // during fee calculation, producing wrong or incomplete fee quotes.
   fc::raw::scoped_pq_format fmt(
      _db.is_pq_serialization_active() ? fc::raw::pq_format::current : fc::raw::pq_format::legacy );

   vector< fc::variant > result;
   result.reserve(ops.size());
   const asset_object& a = *get_asset_from_string(asset_id_or_symbol);
   get_required_fees_helper helper(
      _db.current_fee_schedule(),
      a.options.core_exchange_rate,
      GET_REQUIRED_FEES_MAX_RECURSION );
   for( operation& op : _ops )
   {
      result.push_back( helper.set_op_fees( op ) );
   }
   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Proposed transactions                                            //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<proposal_object> database_api::get_proposed_transactions( const std::string account_id_or_name )const
{
   return my->get_proposed_transactions( account_id_or_name );
}

vector<proposal_object> database_api_impl::get_proposed_transactions( const std::string account_id_or_name )const
{
   // api_helper_indexes plugin is required for accessing the secondary index
   FC_ASSERT( _app_options && _app_options->has_api_helper_indexes_plugin,
              "api_helper_indexes plugin is not enabled on this server." );

   const auto& proposal_idx = _db.get_index_type< primary_index< proposal_index > >();
   const auto& proposals_by_account = proposal_idx.get_secondary_index<graphene::chain::required_approval_index>();

   vector<proposal_object> result;
   const account_id_type id = get_account_from_string(account_id_or_name)->get_id();

   auto required_approvals_itr = proposals_by_account._account_to_proposals.find( id );
   if( required_approvals_itr != proposals_by_account._account_to_proposals.end() )
   {
      result.reserve( required_approvals_itr->second.size() );
      for( auto proposal_id : required_approvals_itr->second )
      {
         result.push_back( proposal_id(_db) );
      }
   }
   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Blinded balances                                                 //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<blinded_balance_object> database_api::get_blinded_balances(
                                  const flat_set<commitment_type>& commitments )const
{
   return my->get_blinded_balances( commitments );
}

vector<blinded_balance_object> database_api_impl::get_blinded_balances(
                                  const flat_set<commitment_type>& commitments )const
{
   vector<blinded_balance_object> result; result.reserve(commitments.size());
   const auto& bal_idx = _db.get_index_type<blinded_balance_index>();
   const auto& by_commitment_idx = bal_idx.indices().get<by_commitment>();
   for( const auto& c : commitments )
   {
      auto itr = by_commitment_idx.find( c );
      if( itr != by_commitment_idx.end() )
         result.push_back( *itr );
   }
   return result;
}

flat_map<asset_id_type, uint32_t> database_api::get_stealth_effective_set()const
{
   return my->get_stealth_effective_set();
}

flat_map<asset_id_type, uint32_t> database_api_impl::get_stealth_effective_set()const
{
   // Read-only copy of the consensus counters (empty pre-activation: the
   // singleton may not exist on old databases replaying without it).
   const auto& idx = _db.get_index_type<stealth_status_index>().indices();
   if( idx.empty() )
      return flat_map<asset_id_type, uint32_t>();
   return idx.begin()->unspent_blind_count;
}

stealth_status_object database_api::get_stealth_status()const
{
   return my->get_stealth_status();
}

stealth_status_object database_api_impl::get_stealth_status()const
{
   const auto& idx = _db.get_index_type<stealth_status_index>().indices();
   if( idx.empty() )
      return stealth_status_object();
   return *idx.begin();
}

vector<blinded_balance_object> database_api::get_stealth_outputs(
   asset_id_type asset_id, bool unspent_only )const
{
   return my->get_stealth_outputs( asset_id, unspent_only );
}

vector<blinded_balance_object> database_api_impl::get_stealth_outputs(
   asset_id_type asset_id, bool unspent_only )const
{
   // Index-backed enumeration (no chain scan): asset match + post-fork
   // creation metadata; spent excluded on the unspent_only view. Read-only.
   vector<blinded_balance_object> result;
   const auto& idx = _db.get_index_type<blinded_balance_index>().indices();
   for( const auto& o : idx )
   {
      if( o.asset_id != asset_id )
         continue;
      if( o.created_block == 0 )
         continue;
      if( unspent_only && o.spent )
         continue;
      result.push_back( o );
   }
   return result;
}

// --- receive-path RP3: bulk-by-height scans (enumerate-don't-compute) ---

namespace {
// Shared range validation: refuse inverted/too-wide/head-overflow (fail-closed,
// no silent clamp).
void rp3_check_range( const database& db, uint32_t from, uint32_t to )
{
   FC_ASSERT( to >= from, "to_block before from_block" );
   FC_ASSERT( to - from <= GRAPHENE_STEALTH_SCAN_MAX_BLOCKS,
              "range exceeds GRAPHENE_STEALTH_SCAN_MAX_BLOCKS" );
   const uint32_t head = db.head_block_num();
   FC_ASSERT( to <= head, "to_block past head (${h})", ("h", head) );
}

void rp3_collect_recognition( const operation& op,
                              uint32_t block_num, uint32_t trx_in_block, uint32_t op_in_trx,
                              vector<stealth_recognition_entry>& out )
{
   auto push = [&]( const graphene::protocol::stealth_recognition& rec,
                    const commitment_type& cmt, uint32_t output_index ) {
      stealth_recognition_entry e;
      e.block_num = block_num; e.trx_in_block = trx_in_block;
      e.op_in_trx = op_in_trx; e.output_index = output_index;
      e.commitment = cmt; e.recognition = rec;
      out.push_back( std::move( e ) );
   };
   switch( op.which() ) {
      case operation::tag<transfer_to_blind_operation>::value: {
         const auto& o = op.get<transfer_to_blind_operation>();
         for( uint32_t i = 0; i < o.outputs.size(); ++i )
            if( o.outputs[i].stealth_memo.valid() )
               push( graphene::protocol::stealth_recognition{
                        o.outputs[i].stealth_memo->one_time_key,
                        o.outputs[i].stealth_memo->to.valid()
                           ? *o.outputs[i].stealth_memo->to : public_key_type(),
                        o.outputs[i].stealth_memo->encrypted_memo },
                     o.outputs[i].commitment, i );
         break;
      }
      case operation::tag<blind_transfer_operation>::value: {
         const auto& o = op.get<blind_transfer_operation>();
         for( uint32_t i = 0; i < o.outputs.size(); ++i )
            if( o.outputs[i].stealth_memo.valid() )
               push( graphene::protocol::stealth_recognition{
                        o.outputs[i].stealth_memo->one_time_key,
                        o.outputs[i].stealth_memo->to.valid()
                           ? *o.outputs[i].stealth_memo->to : public_key_type(),
                        o.outputs[i].stealth_memo->encrypted_memo },
                     o.outputs[i].commitment, i );
         break;
      }
      case operation::tag<stealth_transfer_operation>::value: {
         const auto& o = op.get<stealth_transfer_operation>();
         for( uint32_t i = 0; i < o.outputs.size(); ++i )
            if( o.outputs[i].recognition.valid() )
               push( *o.outputs[i].recognition, o.outputs[i].commitment, i );
         break;
      }
      case operation::tag<turnstile_reproof_operation>::value: {
         const auto& o = op.get<turnstile_reproof_operation>();
         if( o.new_output.recognition.valid() )
            push( *o.new_output.recognition, o.new_output.commitment, 0 );
         break;
      }
      case operation::tag<stealth_explicit_spend_operation>::value: {
         const auto& o = op.get<stealth_explicit_spend_operation>();
         for( uint32_t i = 0; i < o.outputs.size(); ++i )
            if( o.outputs[i].recognition.valid() )
               push( *o.outputs[i].recognition, o.outputs[i].commitment, i );
         break;
      }
      case operation::tag<stealth_pool_exchange_operation>::value: {
         const auto& o = op.get<stealth_pool_exchange_operation>();
         if( o.output.recognition.valid() )
            push( *o.output.recognition, o.output.commitment, 0 );
         break;
      }
      default: break;
   }
}

void rp3_collect_nullifiers( const operation& op,
                             uint32_t block_num, uint32_t trx_in_block,
                             vector<stealth_nullifier_entry>& out )
{
   auto push = [&]( const std::vector<char>& image33,
                    uint32_t block_num, uint32_t trx_in_block ) {
      stealth_nullifier_entry e;
      e.block_num = block_num; e.trx_in_block = trx_in_block;
      e.key_image = graphene::chain::nullifier_key( image33 );
      out.push_back( std::move( e ) );
   };
   switch( op.which() ) {
      case operation::tag<stealth_transfer_operation>::value: {
         const auto& o = op.get<stealth_transfer_operation>();
         for( const auto& in : o.inputs ) {
            push( std::vector<char>( in.key_image.begin(), in.key_image.end() ),
                  block_num, trx_in_block );
            push( std::vector<char>( in.alt_key_image.begin(), in.alt_key_image.end() ),
                  block_num, trx_in_block );
         }
         break;
      }
      case operation::tag<stealth_explicit_spend_operation>::value: {
         const auto& o = op.get<stealth_explicit_spend_operation>();
         for( const auto& in : o.inputs ) {
            push( std::vector<char>( in.key_image_v1.begin(), in.key_image_v1.end() ),
                  block_num, trx_in_block );
            push( std::vector<char>( in.key_image_v2.begin(), in.key_image_v2.end() ),
                  block_num, trx_in_block );
         }
         break;
      }
      case operation::tag<stealth_pool_exchange_operation>::value: {
         const auto& o = op.get<stealth_pool_exchange_operation>();
         push( std::vector<char>( o.input.key_image.begin(), o.input.key_image.end() ),
               block_num, trx_in_block );
         push( std::vector<char>( o.input.alt_key_image.begin(), o.input.alt_key_image.end() ),
               block_num, trx_in_block );
         break;
      }
      // op106 turnstile records NO nullifiers (consumes via blinded_balance_index);
      // matches stealth_evaluator.cpp do_apply — nothing to add.
      default: break;
   }
}
} // anonymous namespace

vector<stealth_recognition_entry> database_api::get_stealth_recognitions(
   uint32_t from_block, uint32_t to_block )const
{
   return my->get_stealth_recognitions( from_block, to_block );
}

vector<stealth_recognition_entry> database_api_impl::get_stealth_recognitions(
   uint32_t from_block, uint32_t to_block )const
{
   rp3_check_range( _db, from_block, to_block );
   vector<stealth_recognition_entry> result;
   for( uint32_t n = from_block; n <= to_block; ++n ) {
      auto opt = _db.fetch_block_by_number( n );
      if( !opt ) continue;
      for( uint32_t t = 0; t < opt->transactions.size(); ++t ) {
         for( uint32_t k = 0; k < opt->transactions[t].operations.size(); ++k )
            rp3_collect_recognition( opt->transactions[t].operations[k],
                                     n, t, k, result );
      }
   }
   return result;
}

vector<stealth_nullifier_entry> database_api::get_stealth_nullifiers(
   uint32_t from_block, uint32_t to_block )const
{
   return my->get_stealth_nullifiers( from_block, to_block );
}

vector<stealth_nullifier_entry> database_api_impl::get_stealth_nullifiers(
   uint32_t from_block, uint32_t to_block )const
{
   rp3_check_range( _db, from_block, to_block );
   vector<stealth_nullifier_entry> result;
   for( uint32_t n = from_block; n <= to_block; ++n ) {
      auto opt = _db.fetch_block_by_number( n );
      if( !opt ) continue;
      for( uint32_t t = 0; t < opt->transactions.size(); ++t ) {
         for( uint32_t k = 0; k < opt->transactions[t].operations.size(); ++k )
            rp3_collect_nullifiers( opt->transactions[t].operations[k], n, t, result );
      }
   }
   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
//  Withdrawals                                                     //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<withdraw_permission_object> database_api::get_withdraw_permissions_by_giver(
                                      const std::string account_id_or_name,
                                      withdraw_permission_id_type start,
                                      uint32_t limit)const
{
   return my->get_withdraw_permissions_by_giver( account_id_or_name, start, limit );
}

vector<withdraw_permission_object> database_api_impl::get_withdraw_permissions_by_giver(
                                      const std::string account_id_or_name,
                                      withdraw_permission_id_type start,
                                      uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_withdraw_permissions_by_giver;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<withdraw_permission_object> result;

   const auto& withdraw_idx = _db.get_index_type<withdraw_permission_index>().indices().get<by_from>();
   auto withdraw_index_end = withdraw_idx.end();
   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto withdraw_itr = withdraw_idx.lower_bound(boost::make_tuple(account, object_id_type(start)));
   while( withdraw_itr != withdraw_index_end && withdraw_itr->withdraw_from_account == account
          && result.size() < limit )
   {
      result.push_back(*withdraw_itr);
      ++withdraw_itr;
   }
   return result;
}

vector<withdraw_permission_object> database_api::get_withdraw_permissions_by_recipient(
                                      const std::string account_id_or_name,
                                      withdraw_permission_id_type start,
                                      uint32_t limit)const
{
   return my->get_withdraw_permissions_by_recipient( account_id_or_name, start, limit );
}

vector<withdraw_permission_object> database_api_impl::get_withdraw_permissions_by_recipient(
                                      const std::string account_id_or_name,
                                      withdraw_permission_id_type start,
                                      uint32_t limit)const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_withdraw_permissions_by_recipient;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<withdraw_permission_object> result;

   const auto& withdraw_idx = _db.get_index_type<withdraw_permission_index>().indices().get<by_authorized>();
   auto withdraw_index_end = withdraw_idx.end();
   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto withdraw_itr = withdraw_idx.lower_bound(boost::make_tuple(account, object_id_type(start)));
   while(withdraw_itr != withdraw_index_end && withdraw_itr->authorized_account == account && result.size() < limit)
   {
      result.push_back(*withdraw_itr);
      ++withdraw_itr;
   }
   return result;
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
//  HTLC                                                            //
//                                                                  //
//////////////////////////////////////////////////////////////////////

optional<htlc_object> database_api::get_htlc( htlc_id_type id, optional<bool> subscribe )const
{
   return my->get_htlc( id, subscribe );
}

fc::optional<htlc_object> database_api_impl::get_htlc( htlc_id_type id, optional<bool> subscribe )const
{
   auto obj = get_objects( { object_id_type(id) }, subscribe ).front();
   if ( !obj.is_null() )
   {
      return fc::optional<htlc_object>(obj.template as<htlc_object>(GRAPHENE_MAX_NESTED_OBJECTS));
   }
   return fc::optional<htlc_object>();
}

vector<htlc_object> database_api::get_htlc_by_from( const std::string account_id_or_name,
                                                    htlc_id_type start, uint32_t limit )const
{
   return my->get_htlc_by_from(account_id_or_name, start, limit);
}

vector<htlc_object> database_api_impl::get_htlc_by_from( const std::string account_id_or_name,
                                                         htlc_id_type start, uint32_t limit ) const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_htlc_by;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<htlc_object> result;

   const auto& htlc_idx = _db.get_index_type< htlc_index >().indices().get< by_from_id >();
   auto htlc_index_end = htlc_idx.end();
   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto htlc_itr = htlc_idx.lower_bound(boost::make_tuple(account, object_id_type(start)));

   while(htlc_itr != htlc_index_end && htlc_itr->transfer.from == account && result.size() < limit)
   {
      result.push_back(*htlc_itr);
      ++htlc_itr;
   }
   return result;
}

vector<htlc_object> database_api::get_htlc_by_to( const std::string account_id_or_name,
                                                  htlc_id_type start, uint32_t limit )const
{
   return my->get_htlc_by_to(account_id_or_name, start, limit);
}

vector<htlc_object> database_api_impl::get_htlc_by_to( const std::string account_id_or_name,
                                                       htlc_id_type start, uint32_t limit ) const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_htlc_by;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<htlc_object> result;

   const auto& htlc_idx = _db.get_index_type< htlc_index >().indices().get< by_to_id >();
   auto htlc_index_end = htlc_idx.end();
   const account_id_type account = get_account_from_string(account_id_or_name)->get_id();
   auto htlc_itr = htlc_idx.lower_bound(boost::make_tuple(account, object_id_type(start)));

   while(htlc_itr != htlc_index_end && htlc_itr->transfer.to == account && result.size() < limit)
   {
      result.push_back(*htlc_itr);
      ++htlc_itr;
   }
   return result;
}

vector<htlc_object> database_api::list_htlcs(const htlc_id_type start, uint32_t limit)const
{
   return my->list_htlcs(start, limit);
}

vector<htlc_object> database_api_impl::list_htlcs(const htlc_id_type start, uint32_t limit) const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_list_htlcs;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   vector<htlc_object> result;
   const auto& htlc_idx = _db.get_index_type<htlc_index>().indices().get<by_id>();
   auto itr = htlc_idx.lower_bound(object_id_type(start));
   while(itr != htlc_idx.end() && result.size() < limit)
   {
      result.push_back(*itr);
      ++itr;
   }
   return result;
}

optional<registry_object> database_api::get_registry_entry( const std::string& account_id_or_name )const
{
   return my->get_registry_entry( account_id_or_name );
}

optional<registry_object> database_api_impl::get_registry_entry( const std::string& account_id_or_name )const
{
   const account_object* account = get_account_from_string( account_id_or_name );
   if( !account )
      return optional<registry_object>();

   const auto& idx = _db.get_index_type<registry_index>().indices().get<by_account>();
   auto itr = idx.find( account->get_id() );
   if( itr != idx.end() )
      return *itr;
   return optional<registry_object>();
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Tickets                                                          //
//                                                                  //
//////////////////////////////////////////////////////////////////////

vector<ticket_object> database_api::list_tickets(
            const optional<uint32_t>& limit,
            const optional<ticket_id_type>& start_id )const
{
   const auto& idx = my->_db.get_index_type<ticket_index>().indices().get<by_id>();
   return my->get_objects_by_x< ticket_object,
                                ticket_id_type
                               >( &application_options::api_limit_get_tickets,
                                  idx, limit, start_id );
}

vector<ticket_object> database_api::get_tickets_by_account(
            const std::string& account_name_or_id,
            const optional<uint32_t>& limit,
            const optional<ticket_id_type>& start_id )const
{
   account_id_type account = my->get_account_from_string(account_name_or_id)->get_id();
   const auto& idx = my->_db.get_index_type<ticket_index>().indices().get<by_account>();
   return my->get_objects_by_x< ticket_object,
                                ticket_id_type
                               >( &application_options::api_limit_get_tickets,
                                  idx, limit, start_id, account );
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// State sync API (Phase M8)                                        //
//                                                                  //
//////////////////////////////////////////////////////////////////////

cse::state_anchor_info database_api::get_state_anchor( uint32_t anchor_height )const
{
   return cse::get_state_anchor_info( &my->_db, anchor_height );
}

cse::snapshot_manifest database_api::get_state_manifest( object_id_type anchor_id )const
{
   // Look up the anchor object to get its height
   const auto& anchor = my->_db.get< state_anchor_object >( anchor_id );
   uint32_t anchor_height = anchor.anchor_record.anchor_height;

   // Generate segments from current DB state
   auto segments = cse::generate_state_segments( &my->_db, anchor_height );

   // Build manifest
   cse::snapshot_manifest manifest;
   manifest.object_count = 0;
   for (const auto& seg : segments) {
      // Each segment starts with type(4 LE) + length(8 LE)
      if (seg.size() >= 12) {
         uint64_t length = load_u64_le(seg.data() + 4);
         manifest.object_count += 1; // approximate - count segments
      }
      fc::sha256::encoder enc;
      enc.write(seg.data(), seg.size());
      manifest.segment_hashes.push_back(enc.result());
   }

   // Get the anchor record for digests
   manifest.state_muhash = anchor.anchor_record.state_muhash;
   manifest.state_mmr_root = anchor.anchor_record.state_mmr_root;
   manifest.object_count = anchor.anchor_record.object_count;

   // Anchor hash = H(anchor_block_id)
   {
      fc::sha256::encoder enc;
      enc.write((const char*)&anchor.anchor_record.anchor_block_id, sizeof(fc::ripemd160));
      manifest.anchor_hash = enc.result();
   }

   return manifest;
}

std::vector<char> database_api::get_state_segment( object_id_type anchor_id, uint32_t segment_index )const
{
   // Look up the anchor object to get its height
   const auto& anchor = my->_db.get< state_anchor_object >( anchor_id );
   uint32_t anchor_height = anchor.anchor_record.anchor_height;

   // Generate segments from current DB state
   auto segments = cse::generate_state_segments( &my->_db, anchor_height );

   if (segment_index >= segments.size())
      return {}; // empty vector for out of range

   return segments[segment_index];
}

//////////////////////////////////////////////////////////////////////
//                                                                  //
// Private methods                                                  //
//                                                                  //
//////////////////////////////////////////////////////////////////////

const account_object* database_api_helper::get_account_from_string( const std::string& name_or_id,
                                                                  bool throw_if_not_found ) const
{
   // TODO cache the result to avoid repeatly fetching from db
   if( name_or_id.empty() )
   {
      if( throw_if_not_found )
         FC_THROW_EXCEPTION( fc::assert_exception, "no such account" );
      else
         return nullptr;
   }
   const account_object* account_ptr = nullptr;
   if( 0 != std::isdigit(name_or_id[0]) )
      account_ptr = _db.find(fc::variant(name_or_id, 1).as<account_id_type>(1));
   else
   {
      const auto& idx = _db.get_index_type<account_index>().indices().get<by_name>();
      auto itr = idx.find(name_or_id);
      if (itr != idx.end())
         account_ptr = &(*itr);
   }
   if(throw_if_not_found)
      FC_ASSERT( account_ptr, "no such account" );
   return account_ptr;
}

const asset_object* database_api_helper::get_asset_from_string( const std::string& symbol_or_id,
                                                              bool throw_if_not_found ) const
{
   // TODO cache the result to avoid repeatly fetching from db
   if( symbol_or_id.empty() )
   {
      if( throw_if_not_found )
         FC_THROW_EXCEPTION( fc::assert_exception, "no such asset" );
      else
         return nullptr;
   }
   const asset_object* asset_ptr = nullptr;
   if( 0 != std::isdigit(symbol_or_id[0]) )
      asset_ptr = _db.find(fc::variant(symbol_or_id, 1).as<asset_id_type>(1));
   else
   {
      const auto& idx = _db.get_index_type<asset_index>().indices().get<by_symbol>();
      auto itr = idx.find(symbol_or_id);
      if (itr != idx.end())
         asset_ptr = &(*itr);
   }
   if(throw_if_not_found)
      FC_ASSERT( asset_ptr, "no such asset" );
   return asset_ptr;
}

// helper function
vector<optional<extended_asset_object>> database_api_impl::get_assets( const vector<asset_id_type>& asset_ids,
                                                                       optional<bool> subscribe )const
{
   bool to_subscribe = get_whether_to_subscribe( subscribe );
   vector<optional<extended_asset_object>> result; result.reserve(asset_ids.size());
   std::transform(asset_ids.begin(), asset_ids.end(), std::back_inserter(result),
           [this,to_subscribe](asset_id_type id) -> optional<extended_asset_object> {
      if(auto o = _db.find(id))
      {
         if( to_subscribe )
            subscribe_to_item( id );
         return extend_asset( *o );
      }
      return {};
   });
   return result;
}

// helper function
vector<limit_order_object> database_api_impl::get_limit_orders( const asset_id_type a, const asset_id_type b,
                                                                const uint32_t limit )const
{
   FC_ASSERT( _app_options, "Internal error" );
   const auto configured_limit = _app_options->api_limit_get_limit_orders;
   FC_ASSERT( limit <= configured_limit,
              "limit can not be greater than ${configured_limit}",
              ("configured_limit", configured_limit) );

   const auto& limit_order_idx = _db.get_index_type<limit_order_index>();
   const auto& limit_price_idx = limit_order_idx.indices().get<by_price>();

   vector<limit_order_object> result;
   result.reserve(limit*2);

   uint32_t count = 0;
   auto limit_itr = limit_price_idx.lower_bound(price::max(a,b));
   auto limit_end = limit_price_idx.upper_bound(price::min(a,b));
   while(limit_itr != limit_end && count < limit)
   {
      result.push_back(*limit_itr);
      ++limit_itr;
      ++count;
   }
   count = 0;
   limit_itr = limit_price_idx.lower_bound(price::max(b,a));
   limit_end = limit_price_idx.upper_bound(price::min(b,a));
   while(limit_itr != limit_end && count < limit)
   {
      result.push_back(*limit_itr);
      ++limit_itr;
      ++count;
   }

   return result;
}

bool database_api_impl::is_impacted_account( const flat_set<account_id_type>& accounts)
{
   if( _subscribed_accounts.empty() || accounts.empty() )
      return false;

   return std::any_of(accounts.begin(), accounts.end(), [this](const account_id_type& account) {
      return _subscribed_accounts.find(account) != _subscribed_accounts.end();
   });
}

void database_api_impl::broadcast_updates( const vector<variant>& updates )
{
   if( !updates.empty() && _subscribe_callback ) {
      auto capture_this = shared_from_this();
      fc::async([capture_this,updates](){
          if(capture_this->_subscribe_callback)
            capture_this->_subscribe_callback( fc::variant(updates) );
      });
   }
}

void database_api_impl::broadcast_market_updates( const market_queue_type& queue)
{
   if( !queue.empty() )
   {
      auto capture_this = shared_from_this();
      fc::async([capture_this, this, queue](){
          for( const auto& item : queue )
          {
            auto sub = _market_subscriptions.find(item.first);
            if( sub != _market_subscriptions.end() )
                sub->second( fc::variant(item.second ) );
          }
      });
   }
}

void database_api_impl::on_objects_removed( const vector<object_id_type>& ids,
                                            const vector<const object*>& objs,
                                            const flat_set<account_id_type>& impacted_accounts )
{
   handle_object_changed(_notify_remove_create, false, ids, impacted_accounts,
      [objs](object_id_type id) -> const object* {
         auto it = std::find_if(
               objs.begin(), objs.end(),
               [id](const object* o) {return o != nullptr && o->id == id;});

         if (it != objs.end())
            return *it;

         return nullptr;
      }
   );
}

void database_api_impl::on_objects_new( const vector<object_id_type>& ids,
                                        const flat_set<account_id_type>& impacted_accounts )
{
   handle_object_changed(_notify_remove_create, true, ids, impacted_accounts,
      std::bind(&object_database::find_object, &_db, std::placeholders::_1)
   );
}

void database_api_impl::on_objects_changed( const vector<object_id_type>& ids,
                                            const flat_set<account_id_type>& impacted_accounts )
{
   handle_object_changed(false, true, ids, impacted_accounts,
      std::bind(&object_database::find_object, &_db, std::placeholders::_1)
   );
}

void database_api_impl::handle_object_changed( bool force_notify,
                                               bool full_object,
                                               const vector<object_id_type>& ids,
                                               const flat_set<account_id_type>& impacted_accounts,
                                               std::function<const object*(object_id_type id)> find_object )
{
   if( _subscribe_callback )
   {
      vector<variant> updates;

      for(auto id : ids)
      {
         if( force_notify || is_subscribed_to_item(id) || is_impacted_account(impacted_accounts) )
         {
            if( full_object )
            {
               auto obj = find_object(id);
               if( obj )
               {
                  updates.emplace_back( obj->to_variant() );
               }
            }
            else
            {
               updates.emplace_back( fc::variant( id, 1 ) );
            }
         }
      }

      if( !updates.empty() )
         broadcast_updates(updates);
   }

   if( !_market_subscriptions.empty() )
   {
      market_queue_type broadcast_queue;

      for(auto id : ids)
      {
         if( id.is<call_order_id_type>() )
         {
            enqueue_if_subscribed_to_market<call_order_object>( find_object(id), broadcast_queue, full_object );
         }
         else if( id.is<limit_order_id_type>() )
         {
            enqueue_if_subscribed_to_market<limit_order_object>( find_object(id), broadcast_queue, full_object );
         }
         else if( id.is<force_settlement_id_type>() )
         {
            enqueue_if_subscribed_to_market<force_settlement_object>( find_object(id), broadcast_queue,
                                                                      full_object );
         }
      }

      if( !broadcast_queue.empty() )
         broadcast_market_updates(broadcast_queue);
   }
}

/** note: this method cannot yield because it is called in the middle of
 * apply a block.
 */
void database_api_impl::on_applied_block()
{
   //------------------------------------------------------------------------------
   // R3-API-05: Invalidate PQ migration stats cache on each applied block so
   // the next RPC call recomputes from current state (maintenance sweep).
   //------------------------------------------------------------------------------
   _pq_migration_cache_time = fc::time_point_sec();

   if (_block_applied_callback)
   {
      auto capture_this = shared_from_this();
      block_id_type block_id = _db.head_block_id();
      fc::async([this,capture_this,block_id](){
         _block_applied_callback(fc::variant(block_id, 1));
      });
   }

   if( _market_subscriptions.empty() )
      return;

   const auto& ops = _db.get_applied_operations();
   map< std::pair<asset_id_type,asset_id_type>, vector<pair<operation, operation_result>> > subscribed_markets_ops;
   for(const optional< operation_history_object >& o_op : ops)
   {
      if( !o_op.valid() )
         continue;
      const operation_history_object& op = *o_op;

      optional< std::pair<asset_id_type,asset_id_type> > market;
      switch(op.op.which())
      {
         /*  This is sent via the object_changed callback
         case operation::tag<limit_order_create_operation>::value:
            market = op.op.get<limit_order_create_operation>().get_market();
            break;
         */
         case operation::tag<fill_order_operation>::value:
            market = op.op.get<fill_order_operation>().get_market();
            break;
            /*
         case operation::tag<limit_order_cancel_operation>::value:
         */
         default: break;
      }
      if( market.valid() && _market_subscriptions.count(*market) > 0 )
         // FIXME this may cause fill_order_operation be pushed before order creation
         subscribed_markets_ops[*market].emplace_back(std::make_pair(op.op, op.result));
   }
   /// we need to ensure the database_api is not deleted for the life of the async operation
   auto capture_this = shared_from_this();
   fc::async([this,capture_this,subscribed_markets_ops](){
      for(auto item : subscribed_markets_ops)
      {
         auto itr = _market_subscriptions.find(item.first);
         if(itr != _market_subscriptions.end())
            itr->second(fc::variant(item.second, GRAPHENE_NET_MAX_NESTED_OBJECTS));
      }
   });
}

} } // graphene::app
