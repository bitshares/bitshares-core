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

#include <memory>
#include <fc/time.hpp>
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/oracle.hpp>

namespace graphene { namespace protocol {
   struct fee_schedule;

   struct htlc_options
   {
      uint32_t max_timeout_secs;
      uint32_t max_preimage_size;
   };

   struct custom_authority_options_type
   {
      uint32_t max_custom_authority_lifetime_seconds = GRAPHENE_DEFAULT_MAX_CUSTOM_AUTHORITY_LIFETIME_SECONDS;
      uint32_t max_custom_authorities_per_account = GRAPHENE_DEFAULT_MAX_CUSTOM_AUTHORITIES_PER_ACCOUNT;
      uint32_t max_custom_authorities_per_account_op = GRAPHENE_DEFAULT_MAX_CUSTOM_AUTHORITIES_PER_ACCOUNT_OP;
      uint32_t max_custom_authority_restrictions = GRAPHENE_DEFAULT_MAX_CUSTOM_AUTHORITY_RESTRICTIONS;
   };

   struct chain_parameters
   {
      /// PQ scheme-mask bits. The value-bearing approved set is ML-DSA-87 only.
      static constexpr uint32_t PQ_SCHEME_BIT_ML_DSA_87       = 1u << 0;
      static constexpr uint32_t PQ_APPROVED_SCHEME_MASK       = PQ_SCHEME_BIT_ML_DSA_87;
      static constexpr uint32_t PQ_VALID_SCHEME_MASK          = 0x0Fu; // tags 0..3
      static constexpr uint32_t PQ_DISABLE_CONFIDENTIAL_BIT   = 0x40u;
      static constexpr uint32_t PQ_VALID_DISABLED_MASK        =
         PQ_VALID_SCHEME_MASK | PQ_DISABLE_CONFIDENTIAL_BIT;

      /// Fork 3: key-addressed transfers activation time (>= 90 days after Fork 1 placeholder Jan 1 2031).
      static const fc::time_point_sec KA_HARDFORK_BTS_KA_1_TIME_SEC;

      /** using a shared_ptr breaks the circular dependency created between operations and the fee schedule */
      std::shared_ptr<const fee_schedule> current_fees;                  ///< current schedule of fees
      const fee_schedule& get_current_fees() const { FC_ASSERT(current_fees); return *current_fees; }
      fee_schedule& get_mutable_fees() { FC_ASSERT(current_fees); return const_cast<fee_schedule&>(*current_fees); }

      uint8_t                 block_interval                      = GRAPHENE_DEFAULT_BLOCK_INTERVAL; ///< interval in seconds between blocks
      uint32_t                maintenance_interval                = GRAPHENE_DEFAULT_MAINTENANCE_INTERVAL; ///< interval in sections between blockchain maintenance events
      uint8_t                 maintenance_skip_slots              = GRAPHENE_DEFAULT_MAINTENANCE_SKIP_SLOTS; ///< number of block_intervals to skip at maintenance time
      uint32_t                committee_proposal_review_period    = GRAPHENE_DEFAULT_COMMITTEE_PROPOSAL_REVIEW_PERIOD_SEC; ///< minimum time in seconds that a proposed transaction requiring committee authority may not be signed, prior to expiration
      uint32_t                maximum_transaction_size            = GRAPHENE_DEFAULT_MAX_TRANSACTION_SIZE; ///< maximum allowable size in bytes for a transaction
      uint32_t                maximum_block_size                  = GRAPHENE_DEFAULT_MAX_BLOCK_SIZE; ///< maximum allowable size in bytes for a block
      uint32_t                maximum_time_until_expiration       = GRAPHENE_DEFAULT_MAX_TIME_UNTIL_EXPIRATION; ///< maximum lifetime in seconds for transactions to be valid, before expiring
      uint32_t                maximum_proposal_lifetime           = GRAPHENE_DEFAULT_MAX_PROPOSAL_LIFETIME_SEC; ///< maximum lifetime in seconds for proposed transactions to be kept, before expiring
      uint8_t                 maximum_asset_whitelist_authorities = GRAPHENE_DEFAULT_MAX_ASSET_WHITELIST_AUTHORITIES; ///< maximum number of accounts which an asset may list as authorities for its whitelist OR blacklist
      uint8_t                 maximum_asset_feed_publishers       = GRAPHENE_DEFAULT_MAX_ASSET_FEED_PUBLISHERS; ///< the maximum number of feed publishers for a given asset
      uint16_t                maximum_witness_count               = GRAPHENE_DEFAULT_MAX_WITNESSES; ///< maximum number of active witnesses
      uint16_t                maximum_committee_count             = GRAPHENE_DEFAULT_MAX_COMMITTEE; ///< maximum number of active committee_members
      uint16_t                maximum_authority_membership        = GRAPHENE_DEFAULT_MAX_AUTHORITY_MEMBERSHIP; ///< largest number of keys/accounts an authority can have
      uint16_t                reserve_percent_of_fee              = GRAPHENE_DEFAULT_BURN_PERCENT_OF_FEE; ///< the percentage of the network's allocation of a fee that is taken out of circulation
      uint16_t                network_percent_of_fee              = GRAPHENE_DEFAULT_NETWORK_PERCENT_OF_FEE; ///< percent of transaction fees paid to network
      uint16_t                lifetime_referrer_percent_of_fee    = GRAPHENE_DEFAULT_LIFETIME_REFERRER_PERCENT_OF_FEE; ///< percent of fee which should go to lifetime referrer
      uint32_t                cashback_vesting_period_seconds     = GRAPHENE_DEFAULT_CASHBACK_VESTING_PERIOD_SEC; ///< time after cashback rewards are accrued before they become liquid
      share_type              cashback_vesting_threshold          = GRAPHENE_DEFAULT_CASHBACK_VESTING_THRESHOLD; ///< the maximum cashback that can be received without vesting
      bool                    count_non_member_votes              = true; ///< set to false to restrict voting privlegages to member accounts
      bool                    allow_non_member_whitelists         = false; ///< true if non-member accounts may set whitelists and blacklists; false otherwise
      share_type              witness_pay_per_block               = GRAPHENE_DEFAULT_WITNESS_PAY_PER_BLOCK; ///< CORE to be allocated to witnesses (per block)
      uint32_t                witness_pay_vesting_seconds         = GRAPHENE_DEFAULT_WITNESS_PAY_VESTING_SECONDS; ///< vesting_seconds parameter for witness VBO's
      share_type              worker_budget_per_day               = GRAPHENE_DEFAULT_WORKER_BUDGET_PER_DAY; ///< CORE to be allocated to workers (per day)
      uint16_t                max_predicate_opcode                = GRAPHENE_DEFAULT_MAX_ASSERT_OPCODE; ///< predicate_opcode must be less than this number
      share_type              fee_liquidation_threshold           = GRAPHENE_DEFAULT_FEE_LIQUIDATION_THRESHOLD; ///< value in CORE at which accumulated fees in blockchain-issued market assets should be liquidated
      uint16_t                accounts_per_fee_scale              = GRAPHENE_DEFAULT_ACCOUNTS_PER_FEE_SCALE; ///< number of accounts between fee scalings
      uint8_t                 account_fee_scale_bitshifts         = GRAPHENE_DEFAULT_ACCOUNT_FEE_SCALE_BITSHIFTS; ///< number of times to left bitshift account registration fee at each scaling
      uint8_t                 max_authority_depth                 = GRAPHENE_MAX_SIG_CHECK_DEPTH;

      struct ext
      {
         optional< htlc_options > updatable_htlc_options;
         optional< custom_authority_options_type > custom_authority_options;
         optional< uint16_t > market_fee_network_percent;
         optional< uint16_t > maker_fee_discount_percent;
         optional< uint32_t > pq_signature_data_fee;   ///< additional fee per byte of PQ signature data beyond classical 65 bytes
         optional< uint32_t > maximum_signature_data_size; ///< per-block signature-byte budget (bytes)
         optional< bool > pq_serialization_active;     ///< PQ serialization latched on (one-way, cannot be cleared)
         optional< uint32_t > disabled_pq_schemes;    ///< Bit set over pq_public_key_type tags - disabled PQ schemes
         optional< bool > pq_emergency_sunset;        ///< One-way emergency sunset flag for classical-only
         optional< uint32_t > pq_authority_deadline;  ///< Chain time (secs since epoch) after which classical-only authorities stop authorizing. Must be no earlier than PQ activation + 2 years.
         optional< uint32_t > pq_witness_deadline;    ///< Chain time (secs since epoch) after which witnesses without a PQ signing key are descheduled. Must be no earlier than PQ activation + 6 months.
         optional< bool > pq_protected_profile_active; ///< Protected Account Profile enabled (Fork 2, opt-in, one-way latch)
         optional< uint32_t > pq_migration_percent;   ///< Gate G2: percent of active-account value on PQ authorities (tenths of a percent)
         optional< uint32_t > pq_exit_window_seconds; ///< BSIP-141: exit window seconds from vote to disable (default 365 days)
         optional< uint32_t > pq_activation_block_num; ///< Block at which pq_serialization_active took effect. 0 or unset = not active. Set once at promotion.
         optional< uint32_t > pq_confidential_disabled_time; ///< Chain time when disable_confidential was voted in; exit window computed from this value

         // BSIP-149: ECDSA Canary parameters
         optional< std::string > pq_canary_public_key;  ///< Base58-encoded canary public key (BTS-PQ-1)
         optional< std::string > pq_canary_signature;   ///< Hex-encoded canary signature (65-byte compact)
         optional< bool > pq_key_addressing_active;     ///< Fork 3: key-addressed transfers latched on (one-way, cannot be cleared)

         // Stealth merged fields (Track-B, appended at 19-21)
         /// When set, anyone may create reference assets. While absent (the starting
         /// regime) creation is committee-only, so opening it later needs no hardfork.
         /// Appended last: extension tags are append-only.
         optional< bool > allow_public_reference_asset_creation;
         /// Track A guard: OSM-style delay in seconds between computing an oracle's
         /// median and letting margin/settlement consume it. Proposal default is 1h
         /// (GRAPHENE_ORACLE_GUARD_DEFAULT_DELAY_SEC); the committee owns this field.
         /// Appended last: extension tags are append-only.
         optional< uint32_t > oracle_guard_delay_sec;
         /// Stealth hardfork activation latch (one-way, cannot be cleared).
         /// Prerequisite: pq_serialization_active must be true.
         /// Appended last: extension tags are append-only.
         optional< bool > stealth_active;
      };

      extension<ext> extensions;

      void validate()const;
      
      chain_parameters();
      chain_parameters(const chain_parameters& other);
      chain_parameters(chain_parameters&& other);
      chain_parameters& operator=(const chain_parameters& other);
      chain_parameters& operator=(chain_parameters&& other);

      /// If @c market_fee_network_percent in @ref extensions is valid, return the value it contains,
      /// otherwise return 0
      uint16_t get_market_fee_network_percent() const;

      /// If @c maker_fee_discount_percent in @ref extensions is valid, return the value it contains,
      /// otherwise return 0
      uint16_t get_maker_fee_discount_percent() const;

<<<<<<< HEAD
      /// If @c pq_signature_data_fee in @ref extensions is valid, return the value it contains,
      /// otherwise return 0 (no additional PQ signature data fee)
      uint32_t get_pq_signature_data_fee() const;

      /// If @c maximum_signature_data_size in @ref extensions is valid, return the value it contains,
      /// otherwise return GRAPHENE_DEFAULT_MAX_SIGNATURE_DATA_SIZE (10 MiB) so the byte
      /// budget is on by default (GOV-21). An explicit 0 disables the budget.
      uint32_t get_maximum_signature_data_size() const;

      /// If @c maximum_signature_count in @ref extensions is valid, return the value it contains,
      /// otherwise return a derived default based on authority membership limits
      uint32_t get_maximum_signature_count() const;

      /// If @c pq_serialization_active in @ref extensions is valid, return its value,
      /// otherwise return false
      bool get_pq_serialization_active() const;

      /// If @c pq_activation_block_num in @ref extensions is valid, return its value,
      /// otherwise return 0 (PQ serialization never activated on this chain)
      uint32_t get_pq_activation_block_num() const;

      /// If @c disabled_pq_schemes in @ref extensions is valid, return its value,
      /// otherwise return 0 (no schemes disabled)
      uint32_t get_disabled_pq_schemes() const;

      /// If @c pq_emergency_sunset in @ref extensions is valid, return its value,
      /// otherwise return false
      bool get_pq_emergency_sunset() const;

      /// If @c pq_authority_deadline in @ref extensions is valid, return its value,
      /// otherwise return 0 (deadline disabled)
      uint32_t get_pq_authority_deadline() const;

      /// Returns the configured PQ sunset deadline (or 0 if not set).
      /// Emergency sunset requires an explicit pq_authority_deadline; no moving
      /// fallback deadline is synthesized here.
      uint32_t get_pq_sunset_deadline() const;

      /// If @c pq_witness_deadline in @ref extensions is valid, return its value,
      /// otherwise return 0 (deadline disabled)
      uint32_t get_pq_witness_deadline() const;

      /// If @c pq_protected_profile_active in @ref extensions is valid, return its value,
      /// otherwise return false (Protected Profile disabled)
      bool get_pq_protected_profile_active() const;

      /// If @c pq_migration_percent in @ref extensions is valid, return its value,
      /// otherwise return 0 (Gate G2 migration percentage in tenths of a percent)
      uint32_t get_pq_migration_percent() const;

      /// If @c pq_exit_window_seconds in @ref extensions is valid, return its value,
      /// otherwise return 365 days (BSIP-141 default exit window)
      uint32_t get_pq_exit_window_seconds() const;

      /// Returns the chain time when disable_confidential was voted in,
      /// or 0 if confidential ops have not been disabled by committee vote.
      /// Used to compute the BSIP-141 exit window (vote time + pq_exit_window_seconds).
      uint32_t get_pq_confidential_disabled_time() const;

      /// Returns the canary public key as a Base58 string, or empty if not set.
      std::string get_pq_canary_public_key() const;

      /// Returns the canary signature as a hex string, or empty if not set.
      std::string get_pq_canary_signature() const;

      /// If @c pq_key_addressing_active in @ref extensions is valid, return its value,
      /// otherwise return false
      bool get_pq_key_addressing_active() const;

      /// If @c oracle_guard_delay_sec in @ref extensions is valid, return the value it
      /// contains, otherwise return GRAPHENE_ORACLE_GUARD_DEFAULT_DELAY_SEC (1h proposal)
      uint32_t get_oracle_guard_delay_sec() const;

      /// If @c stealth_active in @ref extensions is valid, return its value,
      /// otherwise return false
      bool get_stealth_active() const;

      private:
      static void safe_copy(chain_parameters& to, const chain_parameters& from);
   };

} }  // graphene::protocol

FC_REFLECT( graphene::protocol::htlc_options,
      (max_timeout_secs)
      (max_preimage_size)
)

FC_REFLECT( graphene::protocol::custom_authority_options_type,
      (max_custom_authority_lifetime_seconds)
      (max_custom_authorities_per_account)
      (max_custom_authorities_per_account_op)
      (max_custom_authority_restrictions)
)

FC_REFLECT( graphene::protocol::chain_parameters::ext,
      (updatable_htlc_options)
      (custom_authority_options)
      (market_fee_network_percent)
      (maker_fee_discount_percent)
      (pq_signature_data_fee)
      (maximum_signature_data_size)
      (pq_serialization_active)
      (disabled_pq_schemes)
      (pq_emergency_sunset)
      (pq_authority_deadline)
      (pq_witness_deadline)
      (pq_protected_profile_active)
      (pq_migration_percent)
      (pq_exit_window_seconds)
      (pq_activation_block_num)
      (pq_confidential_disabled_time)
      (pq_canary_public_key)
      (pq_canary_signature)
      (pq_key_addressing_active)
      (allow_public_reference_asset_creation)
      (oracle_guard_delay_sec)
      (stealth_active)
)

FC_REFLECT( graphene::protocol::chain_parameters,
            (current_fees)
            (block_interval)
            (maintenance_interval)
            (maintenance_skip_slots)
            (committee_proposal_review_period)
            (maximum_transaction_size)
            (maximum_block_size)
            (maximum_time_until_expiration)
            (maximum_proposal_lifetime)
            (maximum_asset_whitelist_authorities)
            (maximum_asset_feed_publishers)
            (maximum_witness_count)
            (maximum_committee_count)
            (maximum_authority_membership)
            (reserve_percent_of_fee)
            (network_percent_of_fee)
            (lifetime_referrer_percent_of_fee)
            (cashback_vesting_period_seconds)
            (cashback_vesting_threshold)
            (count_non_member_votes)
            (allow_non_member_whitelists)
            (witness_pay_per_block)
            (worker_budget_per_day)
            (max_predicate_opcode)
            (fee_liquidation_threshold)
            (accounts_per_fee_scale)
            (account_fee_scale_bitshifts)
            (max_authority_depth)
            (extensions)
          )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::chain_parameters )
