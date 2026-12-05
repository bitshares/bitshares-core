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

#include <graphene/chain/types.hpp>
#include <graphene/db/generic_index.hpp>
#include <graphene/protocol/account.hpp>

#include <boost/multi_index/composite_key.hpp>

namespace graphene { namespace chain {
   class database;
   class account_object;
   class vesting_balance_object;

   /**
    * @class account_statistics_object
    * @ingroup object
    * @ingroup implementation
    *
    * This object contains regularly updated statistical data about an account. It is provided for the purpose of
    * separating the account data that changes frequently from the account data that is mostly static, which will
    * minimize the amount of data that must be backed up as part of the undo history everytime a transfer is made.
    */
   class account_statistics_object : public graphene::db::abstract_object<account_statistics_object,
                                               implementation_ids, impl_account_statistics_object_type>
   {
      public:
         account_id_type  owner;

         string           name; ///< redundantly store account name here for better maintenance performance

         /**
          * Keep the most recent operation as a root pointer to a linked list of the transaction history.
          */
         account_history_id_type most_recent_op;
         /** Total operations related to this account. */
         uint64_t                            total_ops = 0;
         /** Total operations related to this account that has been removed from the database. */
         uint64_t                            removed_ops = 0;

         /**
          * When calculating votes it is necessary to know how much is stored in orders (and thus unavailable for
          * transfers). Rather than maintaining an index of [asset,owner,order_id] we will simply maintain the running
          * total here and update it every time an order is created or modified.
          */
         share_type total_core_in_orders;

         /// Total amount of core token in inactive lock_forever tickets
         share_type total_core_inactive;

         /// Total amount of core token in active lock_forever tickets
         share_type total_core_pob;

         /// Total amount of core token in other tickets
         share_type total_core_pol;

         /// Total value of tickets whose current type is lock_forever
         share_type total_pob_value;

         /// Total value of tickets whose current type is not lock_forever
         share_type total_pol_value;

         /// Redundantly store core balance in this object for better maintenance performance.
         /// Only updates on maintenance.
         share_type core_in_balance;

         bool has_cashback_vb = false; ///< redundantly store this for better maintenance performance

         bool is_voting = false; ///< redundately store "if this account is voting" for better maintenance performance

         time_point_sec last_vote_time; ///< last time voted

         /// Voting Power Stats
         ///@{
         uint64_t vp_all = 0;           ///<  all voting power.
         uint64_t vp_active = 0;        ///<  active voting power, if there is no attenuation, it is equal to vp_all.
         uint64_t vp_committee = 0;     ///<  the final voting power for the committees.
         uint64_t vp_witness = 0;       ///<  the final voting power for the witnesses.
         uint64_t vp_worker = 0;        ///<  the final voting power for the workers.
         /// Timestamp of the last count of votes.
         /// If there is no statistics,
         /// the date is less than `_db.get_dynamic_global_properties().last_vote_tally_time`.
         time_point_sec vote_tally_time;
         ///@}

         /// Whether this account owns some CORE asset and is voting
         inline bool has_some_core_voting() const
         {
            return is_voting && ( total_core_in_orders > 0 || core_in_balance > 0 || has_cashback_vb
                                  || total_core_pol > 0 );
         }

         /**
          * Tracks the total fees paid by this account for the purpose of calculating bulk discounts.
          */
         share_type lifetime_fees_paid;

         /**
          * Tracks the fees paid by this account which have not been disseminated to the various parties that receive
          * them yet (registrar, referrer, lifetime referrer, network, etc). This is used as an optimization to avoid
          * doing massive amounts of uint128 arithmetic on each and every operation.
          *
          * These fees will be paid out as vesting cash-back, and this counter will reset during the maintenance
          * interval.
          */
         share_type pending_fees;
         /**
          * Same as @ref pending_fees, except these fees will be paid out as pre-vested cash-back (immediately
          * available for withdrawal) rather than requiring the normal vesting period.
          */
         share_type pending_vested_fees;

         /// Whether this account has pending fees, no matter vested or not
         inline bool has_pending_fees() const { return pending_fees > 0 || pending_vested_fees > 0; }

         /// Whether need to process this account during the maintenance interval
         inline bool need_maintenance() const { return has_some_core_voting() || has_pending_fees(); }

         /// @brief Split up and pay out @ref pending_fees and @ref pending_vested_fees
         void process_fees(const account_object& a, database& d) const;

         /**
          * Core fees are paid into the account_statistics_object by this method
          */
         void pay_fee( share_type core_fee, share_type cashback_vesting_threshold );
   };

   /**
    * @brief Tracks the balance of a single account/asset pair
    * @ingroup object
    *
    * This object is indexed on owner and asset_type so that black swan
    * events in asset_type can be processed quickly.
    */
   class account_balance_object : public abstract_object<account_balance_object,
                                            implementation_ids, impl_account_balance_object_type>
   {
      public:
         account_id_type   owner;
         asset_id_type     asset_type;
         share_type        balance;
         /// Whether need to process this balance object in maintenance interval
         bool              maintenance_flag = false;

         asset get_balance()const { return asset(balance, asset_type); }
         void  adjust_balance(const asset& delta);
   };


   /**
    * @brief This class represents an account on the object graph
    * @ingroup object
    * @ingroup protocol
    *
    * Accounts are the primary unit of authority on the graphene system. Users must have an account in order to use
    * assets, trade in the markets, vote for committee_members, etc.
    */
   class account_object : public graphene::db::abstract_object<account_object, protocol_ids, account_object_type>
   {
      public:
         /**
          * The time at which this account's membership expires.
          * If set to any time in the past, the account is a basic account.
          * If set to time_point_sec::maximum(), the account is a lifetime member.
          * If set to any time not in the past less than time_point_sec::maximum(), the account is an annual member.
          *
          * See @ref is_lifetime_member, @ref is_basic_account, @ref is_annual_member, and @ref is_member
          */
         time_point_sec membership_expiration_date;

         ///The account that paid the fee to register this account. Receives a percentage of referral rewards.
         account_id_type registrar;
         /// The account credited as referring this account. Receives a percentage of referral rewards.
         account_id_type referrer;
         /// The lifetime member at the top of the referral tree. Receives a percentage of referral rewards.
         account_id_type lifetime_referrer;

         /// Percentage of fee which should go to network.
         uint16_t network_fee_percentage = GRAPHENE_DEFAULT_NETWORK_PERCENT_OF_FEE;
         /// Percentage of fee which should go to lifetime referrer.
         uint16_t lifetime_referrer_fee_percentage = 0;
         /// Percentage of referral rewards (leftover fee after paying network and lifetime referrer) which should go
         /// to referrer. The remainder of referral rewards goes to the registrar.
         uint16_t referrer_rewards_percentage = 0;

         /// The account's name. This name must be unique among all account names on the graph. May not be empty.
         string name;

         /**
          * The owner authority represents absolute control over the account. Usually the keys in this authority will
          * be kept in cold storage, as they should not be needed very often and compromise of these keys constitutes
          * complete and irrevocable loss of the account. Generally the only time the owner authority is required is to
          * update the active authority.
          */
         authority owner;
         /// The owner authority contains the hot keys of the account. This authority has control over nearly all
         /// operations the account may perform.
         authority active;

         account_options options;

         /// Pre-calculated for better performance on chain maintenance
         uint16_t num_committee_voted;

         /// The reference implementation records the account's statistics in a separate object. This field contains the
         /// ID of that object.
         account_statistics_id_type statistics;

         /**
          * This is a set of all accounts which have 'whitelisted' this account. Whitelisting is only used in core
          * validation for the purpose of authorizing accounts to hold and transact in whitelisted assets. This
          * account cannot update this set, except by transferring ownership of the account, which will clear it. Other
          * accounts may add or remove their IDs from this set.
          */
         flat_set<account_id_type> whitelisting_accounts;

         /**
          * Optionally track all of the accounts this account has whitelisted or blacklisted, these should
          * be made Immutable so that when the account object is cloned no deep copy is required.  This state is
          * tracked for GUI display purposes.
          *
          * TODO: move white list tracking to its own multi-index container rather than having 4 fields on an
          * account.   This will scale better because under the current design if you whitelist 2000 accounts,
          * then every time someone fetches this account object they will get the full list of 2000 accounts.
          */
         ///@{
         set<account_id_type> whitelisted_accounts;
         set<account_id_type> blacklisted_accounts;
         ///@}


         /**
          * This is a set of all accounts which have 'blacklisted' this account. Blacklisting is only used in core
          * validation for the purpose of forbidding accounts from holding and transacting in whitelisted assets. This
          * account cannot update this set, and it will be preserved even if the account is transferred. Other accounts
          * may add or remove their IDs from this set.
          */
         flat_set<account_id_type> blacklisting_accounts;

         /**
          * Vesting balance which receives cashback_reward deposits.
          */
         optional<vesting_balance_id_type> cashback_vb;

         special_authority owner_special_authority = no_special_authority();
         special_authority active_special_authority = no_special_authority();

         /**
          * This flag is set when the top_n logic sets both authorities,
          * and gets reset when authority or special_authority is set.
          */
         uint8_t top_n_control_flags = 0;
         static const uint8_t top_n_control_owner  = 1;
         static const uint8_t top_n_control_active = 2;

         /**
          * This is a set of assets which the account is allowed to have.
          * This is utilized to restrict buyback accounts to the assets that trade in their markets.
          * In the future we may expand this to allow accounts to e.g. voluntarily restrict incoming transfers.
          */
         optional< flat_set<asset_id_type> > allowed_assets;

         /// The block number when the account was created
         uint32_t       creation_block_num = 0;
         /// The time when the account was created
         time_point_sec creation_time;
         /// BSIP PQ-C section 1: the account's owner change delay in seconds (the chain floor
         /// GRAPHENE_PQ_MIN_OWNER_CHANGE_DELAY applies if larger)
         uint32_t owner_change_delay = 0;
         /// BSIP PQ-D section 1: hidden recovery key commitment (all zero: none) and whether the
         /// account confirmed it (a commitment set by the registrar is inactive until then)
         pq_recovery_commitment_type recovery_commitment;
         bool                        recovery_confirmed = false;
         /// BSIP PQ-D section 5: guardians that decide a dispute freeze (none if empty)
         pq_guardians_type           guardians;
         /// BSIP PQ-D section 7: accounts that can cancel pending changes and freeze the account
         flat_set<account_id_type>   sentinels;
         /// BSIP PQ-D section 8: if not 0, every operation authorised by the active authority is
         /// delayed by this many seconds
         uint32_t                    vault_delay = 0;

         /// true if the account has a confirmed recovery commitment
         bool has_confirmed_recovery()const { return recovery_confirmed && is_set( recovery_commitment ); }

         bool has_special_authority()const
         {
            return (!owner_special_authority.is_type< no_special_authority >())
                || (!active_special_authority.is_type< no_special_authority >());
         }

         template<typename DB>
         const vesting_balance_object& cashback_balance(const DB& db)const
         {
            FC_ASSERT(cashback_vb);
            return db.get(*cashback_vb);
         }

         /// @return true if this is a lifetime member account; false otherwise.
         bool is_lifetime_member()const
         {
            return membership_expiration_date == time_point_sec::maximum();
         }
         /// @return true if this is a basic account; false otherwise.
         bool is_basic_account(time_point_sec now)const
         {
            return now > membership_expiration_date;
         }
         /// @return true if the account is an unexpired annual member; false otherwise.
         /// @note This method will return false for lifetime members.
         bool is_annual_member(time_point_sec now)const
         {
            return !is_lifetime_member() && !is_basic_account(now);
         }
         /// @return true if the account is an annual or lifetime member; false otherwise.
         bool is_member(time_point_sec now)const
         {
            return !is_basic_account(now);
         }
   };

   /**
    *  @brief This secondary index will allow a reverse lookup of all accounts that a particular key or account
    *  is an potential signing authority.
    */
   class account_member_index : public secondary_index
   {
      public:
         virtual void object_inserted( const object& obj ) override;
         virtual void object_removed( const object& obj ) override;
         virtual void about_to_modify( const object& before ) override;
         virtual void object_modified( const object& after  ) override;


         /** given an account or key, map it to the set of accounts that reference it in an active or owner authority */
         map< account_id_type, set<account_id_type> >                    account_to_account_memberships;
         map< public_key_type, set<account_id_type>, pubkey_comparator > account_to_key_memberships;
         /** some accounts use address authorities in the genesis block */
         map< address, set<account_id_type> >                            account_to_address_memberships;


      protected:
         set<account_id_type>                    get_account_members( const account_object& a )const;
         set<public_key_type, pubkey_comparator> get_key_members( const account_object& a )const;
         set<address>                            get_address_members( const account_object& a )const;

         set<account_id_type>                    before_account_members;
         set<public_key_type, pubkey_comparator> before_key_members;
         set<address>                            before_address_members;
   };


   /**
    *  @brief This secondary index will allow fast access to the balance objects
    *         that belonging to an account.
    */
   class balances_by_account_index : public secondary_index
   {
      public:
         virtual void object_inserted( const object& obj ) override;
         virtual void object_removed( const object& obj ) override;
         virtual void about_to_modify( const object& before ) override;
         virtual void object_modified( const object& after  ) override;

         const map< asset_id_type, const account_balance_object* >& get_account_balances(
                  const account_id_type& acct )const;
         const account_balance_object* get_account_balance( const account_id_type& acct,
                                                            const asset_id_type& asset )const;

      private:
         static const uint8_t  bits;
         static const uint64_t mask;

         /** Maps each account to its balance objects */
         vector< vector< map< asset_id_type, const account_balance_object* > > > balances;
         std::stack< object_id_type > ids_being_modified;
   };

   struct by_asset_balance;
   struct by_maintenance_flag;
   /**
    * @ingroup object_index
    */
   typedef multi_index_container<
      account_balance_object,
      indexed_by<
         ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
         ordered_non_unique< tag<by_maintenance_flag>,
                             member< account_balance_object, bool, &account_balance_object::maintenance_flag > >,
         ordered_unique< tag<by_asset_balance>,
            composite_key<
               account_balance_object,
               member<account_balance_object, asset_id_type, &account_balance_object::asset_type>,
               member<account_balance_object, share_type, &account_balance_object::balance>,
               member<account_balance_object, account_id_type, &account_balance_object::owner>
            >,
            composite_key_compare<
               std::less< asset_id_type >,
               std::greater< share_type >,
               std::less< account_id_type >
            >
         >
      >
   > account_balance_object_multi_index_type;

   /**
    * @ingroup object_index
    */
   typedef generic_index<account_balance_object, account_balance_object_multi_index_type> account_balance_index;

   struct by_name;

   /**
    * @ingroup object_index
    */
   typedef multi_index_container<
      account_object,
      indexed_by<
         ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
         ordered_unique< tag<by_name>, member<account_object, string, &account_object::name> >
      >
   > account_multi_index_type;

   /**
    * @ingroup object_index
    */
   typedef generic_index<account_object, account_multi_index_type> account_index;

   struct by_maintenance_seq;
   struct by_voting_power_active;

   /**
    * @ingroup object_index
    */
   typedef multi_index_container<
      account_statistics_object,
      indexed_by<
         ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
         ordered_unique< tag<by_maintenance_seq>,
            composite_key<
               account_statistics_object,
               const_mem_fun<account_statistics_object, bool, &account_statistics_object::need_maintenance>,
               member<account_statistics_object, string, &account_statistics_object::name>
            >
         >,
         ordered_non_unique< tag<by_voting_power_active>,
            composite_key<
               account_statistics_object,
               member<account_statistics_object, time_point_sec, &account_statistics_object::vote_tally_time>,
               member<account_statistics_object, uint64_t, &account_statistics_object::vp_active>
            >,
            composite_key_compare<
               std::greater< time_point_sec >,
               std::greater< uint64_t >
            >
         >
      >
   > account_stats_multi_index_type;

   /**
    * @ingroup object_index
    */
   typedef generic_index<account_statistics_object, account_stats_multi_index_type> account_stats_index;

}}

MAP_OBJECT_ID_TO_TYPE(graphene::chain::account_object)
MAP_OBJECT_ID_TO_TYPE(graphene::chain::account_balance_object)
MAP_OBJECT_ID_TO_TYPE(graphene::chain::account_statistics_object)

FC_REFLECT_TYPENAME( graphene::chain::account_object )
FC_REFLECT_TYPENAME( graphene::chain::account_balance_object )
FC_REFLECT_TYPENAME( graphene::chain::account_statistics_object )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::account_object )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::account_balance_object )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::account_statistics_object )
