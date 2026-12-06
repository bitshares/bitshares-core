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
#pragma once

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/vesting_balance_object.hpp>
#include <graphene/chain/market_object.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/withdraw_permission_object.hpp>
#include <graphene/chain/htlc_object.hpp>
#include <graphene/chain/liquidity_pool_object.hpp>

#include <graphene/api_helper_indexes/api_helper_indexes.hpp>
#include <graphene/market_history/market_history_plugin.hpp>

#include <fc/optional.hpp>

namespace graphene { namespace app {
   using namespace graphene::chain;
   using namespace graphene::market_history;

   struct more_data
   {
      bool balances = false;
      bool vesting_balances = false;
      bool limit_orders = false;
      bool call_orders = false;
      bool settle_orders = false;
      bool proposals = false;
      bool assets = false;
      bool withdraws_from = false;
      bool withdraws_to = false;
      bool htlcs_from = false;
      bool htlcs_to = false;
   };

   struct full_account
   {
      account_object                   account;
      account_statistics_object        statistics;
      string                           registrar_name;
      string                           referrer_name;
      string                           lifetime_referrer_name;
      vector<variant>                  votes;
      optional<vesting_balance_object> cashback_balance;
      vector<account_balance_object>   balances;
      vector<vesting_balance_object>   vesting_balances;
      vector<limit_order_object>       limit_orders;
      vector<call_order_object>        call_orders;
      vector<force_settlement_object>  settle_orders;
      vector<proposal_object>          proposals;
      vector<asset_id_type>            assets;
      vector<withdraw_permission_object> withdraws_from;
      vector<withdraw_permission_object> withdraws_to;
      vector<htlc_object>              htlcs_from;
      vector<htlc_object>              htlcs_to;
      more_data                        more_data_available;
   };

   struct order
   {
      string                     price;
      string                     quote;
      string                     base;
      limit_order_id_type        id;
      account_id_type            owner_id;
      string                     owner_name;
      time_point_sec             expiration;

      order() = default;
      order( const string& _price,
             const string& _quote,
             const string& _base,
             const limit_order_id_type& _id,
             const account_id_type& _oid,
             const string& _oname,
             const time_point_sec& _exp );
   };

   struct order_book
   {
     string                      base;
     string                      quote;
     vector< order >             bids;
     vector< order >             asks;
     order_book() = default;
     order_book( const string& _base, const string& _quote );
   };

   struct market_ticker
   {
      time_point_sec             time;
      string                     base;
      string                     quote;
      string                     latest;
      string                     lowest_ask;
      string                     lowest_ask_base_size;
      string                     lowest_ask_quote_size;
      string                     highest_bid;
      string                     highest_bid_base_size;
      string                     highest_bid_quote_size;
      string                     percent_change;
      string                     base_volume;
      string                     quote_volume;
      optional<object_id_type>   mto_id;

      market_ticker() {}
      market_ticker(const market_ticker_object& mto,
                    const fc::time_point_sec& now,
                    const asset_object& asset_base,
                    const asset_object& asset_quote,
                    const order_book& orders);
      market_ticker(const fc::time_point_sec& now,
                    const asset_object& asset_base,
                    const asset_object& asset_quote);
   };

   struct market_volume
   {
      time_point_sec             time;
      string                     base;
      string                     quote;
      string                     base_volume;
      string                     quote_volume;
   };

   struct market_trade
   {
      int64_t                    sequence = 0;
      fc::time_point_sec         date;
      string                     price;
      string                     amount;
      string                     value;
      string                     type;
      account_id_type            side1_account_id = GRAPHENE_NULL_ACCOUNT;
      account_id_type            side2_account_id = GRAPHENE_NULL_ACCOUNT;
   };

   struct extended_asset_object : asset_object
   {
      extended_asset_object() {}
      explicit extended_asset_object( const asset_object& a ) : asset_object( a ) {}
      explicit extended_asset_object( asset_object&& a ) : asset_object( std::move(a) ) {}

      optional<share_type> total_in_collateral;
      optional<share_type> total_backing_collateral;
   };

   struct extended_liquidity_pool_object : liquidity_pool_object
   {
      extended_liquidity_pool_object() {}
      explicit extended_liquidity_pool_object( const liquidity_pool_object& o ) : liquidity_pool_object( o ) {}
      explicit extended_liquidity_pool_object( liquidity_pool_object&& o ) : liquidity_pool_object( std::move(o) ) {}

      optional<liquidity_pool_ticker_object> statistics;
   };

   struct maybe_signed_block_header : block_header
   {
      maybe_signed_block_header() = default;
      explicit maybe_signed_block_header( const signed_block_header& bh, bool with_witness_signature = true );

      optional<signature_type> witness_signature;
   };

   /**
    * Post-quantum migration KPIs over one page of accounts (plan section 8.5). An account is
    * migrated if neither its owner nor its active authority can be satisfied by secp256k1
    * signatures alone. Stake is the CORE an account holds: balance, open orders and tickets.
    */
   struct pq_migration_stats
   {
      uint32_t                  accounts = 0;
      uint32_t                  migrated = 0;
      uint32_t                  dual_family = 0;            ///< owner and active dual-family
      uint32_t                  light_profile = 0;          ///< BSIP PQ-D section 9
      uint32_t                  with_recovery = 0;          ///< confirmed recovery commitment
      uint32_t                  migrated_with_recovery = 0;
      share_type                stake;
      share_type                stake_migrated;
      share_type                stake_migrated_with_recovery;
      optional<account_id_type> next_start_id;              ///< first account of the next page, if any
   };

   /// Readiness of the active witnesses and committee members (plan section 8.5, PQ-C section 7)
   struct pq_governance_readiness
   {
      uint32_t active_witnesses = 0;
      uint32_t active_witnesses_with_pq_keys = 0;               ///< PQ-C section 7
      uint32_t active_witnesses_dual_family = 0;                ///< PQ-F section 1.3
      uint32_t active_committee_members = 0;
      uint32_t active_committee_members_dual_family_owner = 0;  ///< PQ-C section 7
   };

   /// Feed producer of a market-issued asset and whether it has migrated (plan section 8.6)
   struct pq_feed_producer_status
   {
      account_id_type          producer;
      bool                     migrated = false;
      optional<time_point_sec> last_feed_time;
      bool                     feed_current = false;   ///< published within the feed lifetime
   };

   /**
    * Plan section 8.6: an ECDSA sunset freezes producers that have not migrated, and their
    * feeds expire. at_risk is set if the current feeds of migrated producers are fewer than
    * the asset's minimum_feeds.
    */
   struct pq_feed_readiness
   {
      asset_id_type                   asset_id;
      vector<pq_feed_producer_status> producers;
      uint32_t                        migrated = 0;
      uint32_t                        current_feeds = 0;
      uint32_t                        current_feeds_of_migrated = 0;
      uint8_t                         minimum_feeds = 0;
      bool                            all_migrated = false;
      bool                            at_risk = false;
   };

} }

FC_REFLECT( graphene::app::more_data,
            (balances) (vesting_balances) (limit_orders) (call_orders)
            (settle_orders) (proposals) (assets) (withdraws_from) (withdraws_to) (htlcs_from) (htlcs_to)
          )

FC_REFLECT( graphene::app::full_account,
            (account)
            (statistics)
            (registrar_name)
            (referrer_name)
            (lifetime_referrer_name)
            (votes)
            (cashback_balance)
            (balances)
            (vesting_balances)
            (limit_orders)
            (call_orders)
            (settle_orders)
            (proposals)
            (assets)
            (withdraws_from)
            (withdraws_to)
            (htlcs_from)
            (htlcs_to)
            (more_data_available)
          )

FC_REFLECT( graphene::app::order, (price)(quote)(base)(id)(owner_id)(owner_name)(expiration) )
FC_REFLECT( graphene::app::order_book, (base)(quote)(bids)(asks) )
FC_REFLECT( graphene::app::market_ticker,
            (time)(base)(quote)(latest)(lowest_ask)(lowest_ask_base_size)(lowest_ask_quote_size)
            (highest_bid)(highest_bid_base_size)(highest_bid_quote_size)(percent_change)(base_volume)(quote_volume)
            (mto_id) )
FC_REFLECT( graphene::app::market_volume, (time)(base)(quote)(base_volume)(quote_volume) )
FC_REFLECT( graphene::app::market_trade, (sequence)(date)(price)(amount)(value)(type)
            (side1_account_id)(side2_account_id) )

FC_REFLECT_DERIVED( graphene::app::extended_asset_object, (graphene::chain::asset_object),
                    (total_in_collateral)(total_backing_collateral) )

FC_REFLECT_DERIVED( graphene::app::extended_liquidity_pool_object, (graphene::chain::liquidity_pool_object),
                    (statistics) )

FC_REFLECT_DERIVED( graphene::app::maybe_signed_block_header, (graphene::protocol::block_header),
                    (witness_signature) )

FC_REFLECT( graphene::app::pq_migration_stats,
            (accounts)(migrated)(dual_family)(light_profile)(with_recovery)(migrated_with_recovery)
            (stake)(stake_migrated)(stake_migrated_with_recovery)(next_start_id) )
FC_REFLECT( graphene::app::pq_governance_readiness,
            (active_witnesses)(active_witnesses_with_pq_keys)(active_witnesses_dual_family)
            (active_committee_members)(active_committee_members_dual_family_owner) )
FC_REFLECT( graphene::app::pq_feed_producer_status, (producer)(migrated)(last_feed_time)(feed_current) )
FC_REFLECT( graphene::app::pq_feed_readiness,
            (asset_id)(producers)(migrated)(current_feeds)(current_feeds_of_migrated)(minimum_feeds)
            (all_migrated)(at_risk) )
