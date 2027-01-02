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

#include <graphene/protocol/base.hpp>
#include <graphene/protocol/asset.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/buyback.hpp>
#include <graphene/protocol/special_authority.hpp>
#include <graphene/protocol/vote.hpp>

namespace graphene { namespace protocol {

   bool is_valid_name( const string& s );
   bool is_cheap_name( const string& n );

   /**
    *  @brief Protected Account Profile (BSIP-150, Fork 2).
    *
    *  Opt-in layered defense against stolen keys:
    *  - owner_change_delay_sec: owner authority changes are scheduled, not immediate
    *  - recovery_contest_period_sec: recovery commitments enter a contest window
    *  - guardians: accounts that can contest recovery / authorize vault withdrawals
    *  - vault_mode: outgoing transfers require guardian quorum
    *  - light_profile: delay + recovery without guardians (recovery key only)
    *
    *  Gated behind pq_protected_profile_active chain parameter; zero bytes in
    *  legacy format so historical accounts are unaffected.
    */
   struct protected_profile
   {
      uint32_t owner_change_delay_sec = 604800;           // 7 days default
      uint32_t recovery_contest_period_sec = 86400;       // 1 day default
      flat_set<account_id_type> guardians;                // max 7
      bool vault_mode = false;                            // guardian quorum for transfers
      bool light_profile = false;                         // no guardians, recovery key only

      void validate() const
      {
         FC_ASSERT( guardians.size() <= 7,
                    "Protected profile may have at most 7 guardians" );
         FC_ASSERT( !light_profile || guardians.empty(),
                    "Light profile accounts may not have guardians" );
         FC_ASSERT( !vault_mode || !guardians.empty(),
                    "Vault mode requires at least one guardian" );
      }
   };

   /// These are the fields which can be updated by the active authority.
   struct account_options
   {
      /// The memo key is the key this account will typically use to encrypt/sign transaction memos and other non-
      /// validated account activities. This field is here to prevent confusion if the active authority has zero or
      /// multiple keys in it.
      public_key_type  memo_key;
      /// If this field is set to an account ID other than GRAPHENE_PROXY_TO_SELF_ACCOUNT,
      /// then this account's votes will be ignored; its stake
      /// will be counted as voting for the referenced account's selected votes instead.
      account_id_type voting_account = GRAPHENE_PROXY_TO_SELF_ACCOUNT;

      /// The number of active witnesses this account votes the blockchain should appoint
      /// Must not exceed the actual number of witnesses voted for in @ref votes
      uint16_t num_witness = 0;
      /// The number of active committee members this account votes the blockchain should appoint
      /// Must not exceed the actual number of committee members voted for in @ref votes
      uint16_t num_committee = 0;
      /// This is the list of vote IDs this account votes for. The weight of these votes is determined by this
      /// account's balance of core asset.
      flat_set<vote_id_type> votes;
      extensions_type        extensions;
      /** Post-quantum memo key (gated: zero bytes in legacy format).
       * Uses pq_kem_key_type for ML-KEM-1024 encapsulation key (BTSKEM prefix). */
      fc::raw::pq_gated< optional< pq_kem_key_type > > pq_memo_key;
      /** Protected account profile (gated: zero bytes in legacy format).
       *  When active, owner changes are delayed, recovery requires a
       *  commitment + contest period, and guardian quorum may be required
       *  for vault withdrawals. Gated behind pq_protected_profile_active
       *  chain parameter (Fork 2, opt-in). */
      fc::raw::pq_gated< optional< protected_profile > > pq_protected_profile;

      /** Commitment-mode fields (BSIP-152, gated: zero bytes in legacy format).
       *  commitment_mode: 0=none, 1=commitment, 2=reveal.
       *  commitment: hash commitment to a future authority.
       *  commitment_ref: reference to a prior commitment being opened.
       *  Evaluator enforcement of commitment-mode rules is deferred to the
       *  chain layer (G21-CORE-CHAIN-EVAL). */
      fc::raw::pq_gated< uint8_t >                                      commitment_mode;
      fc::raw::pq_gated< optional< fc::sha256 > >                       commitment;
      fc::raw::pq_gated< optional< fc::sha256 > >                       commitment_ref;

      /// Whether this account is voting
      inline bool is_voting() const
      {
         return ( voting_account != GRAPHENE_PROXY_TO_SELF_ACCOUNT || !votes.empty() );
      }

      uint16_t num_committee_voted() const
      {
         if( voting_account != GRAPHENE_PROXY_TO_SELF_ACCOUNT )
            return 0;
         return std::count_if( votes.begin(), votes.end(),
                               [](vote_id_type v){ return v.type() == vote_id_type::vote_type::committee; } );
      }

      void validate()const;
   };

   /**
    *  @ingroup operations
    */
   struct account_create_operation : public base_operation
   {
      struct ext
      {
         optional< void_t >            null_ext;
         optional< special_authority > owner_special_authority;
         optional< special_authority > active_special_authority;
         optional< buyback_account_options > buyback_options;
      };

      struct fee_params_t
      {
         uint64_t basic_fee      = 5*GRAPHENE_BLOCKCHAIN_PRECISION; ///< the cost to register the cheapest non-free account
         uint64_t premium_fee    = 2000*GRAPHENE_BLOCKCHAIN_PRECISION; ///< the cost to register the cheapest non-free account
         uint32_t price_per_kbyte = GRAPHENE_BLOCKCHAIN_PRECISION;
      };

      asset           fee;
      /// This account pays the fee. Must be a lifetime member.
      account_id_type registrar;

      /// This account receives a portion of the fee split between registrar and referrer. Must be a member.
      account_id_type referrer;
      /// Of the fee split between registrar and referrer, this percentage goes to the referrer. The rest goes to the
      /// registrar.
      uint16_t        referrer_percent = 0;

      string          name;
      authority       owner;
      authority       active;

      account_options options;
      extension< ext > extensions;

      account_id_type fee_payer()const { return registrar; }
      void            validate()const;
      share_type      calculate_fee(const fee_params_t& )const;

      void get_required_active_authorities( flat_set<account_id_type>& a )const
      {
         // registrar should be required anyway as it is the fee_payer(), but we insert it here just to be sure
         a.insert( registrar );
         if( extensions.value.buyback_options.valid() )
            a.insert( extensions.value.buyback_options->asset_to_buy_issuer );
      }
   };

   /**
    * @ingroup operations
    * @brief Update an existing account
    *
    * This operation is used to update an existing account. It can be used to update the authorities,
    * or adjust the options on the account.
    * See @ref graphene::chain::account_object::options for the options which may be updated.
    */
   struct account_update_operation : public base_operation
   {
      struct ext
      {
         optional< void_t >            null_ext;
         optional< special_authority > owner_special_authority;
         optional< special_authority > active_special_authority;
      };

      struct fee_params_t
      {
         share_type fee             = 20 * GRAPHENE_BLOCKCHAIN_PRECISION;
         uint32_t   price_per_kbyte = GRAPHENE_BLOCKCHAIN_PRECISION;
      };

      asset fee;
      /// The account to update
      account_id_type account;

      /// New owner authority. If set, this operation requires owner authority to execute.
      optional<authority> owner;
      /// New active authority. This can be updated by the current active authority.
      optional<authority> active;

      /// New account options
      optional<account_options> new_options;
      extension< ext > extensions;

      account_id_type fee_payer()const { return account; }
      void       validate()const;
      share_type calculate_fee( const fee_params_t& k )const;

      bool is_owner_update()const
      { return owner || extensions.value.owner_special_authority.valid(); }

      void get_required_owner_authorities( flat_set<account_id_type>& a )const
      { if( is_owner_update() ) a.insert( account ); }

      void get_required_active_authorities( flat_set<account_id_type>& a )const
      { if( !is_owner_update() ) a.insert( account ); }
   };

   /**
    * @brief Atomically migrate an account's owner, active, and memo keys to PQ variants.
    *
    * This operation updates all three authorities plus the memo key in a single transaction,
    * reducing cost and coordination during the PQ migration. It is submittable as a proposal
    * for multisig accounts. Weights and thresholds are unchanged; mixed classical/PQ
    * authorities are valid during the transition.
    */
   struct account_migrate_pq_operation : public base_operation
   {
      struct fee_params_t
      {
         share_type fee             = 100 * GRAPHENE_BLOCKCHAIN_PRECISION;
         uint32_t   price_per_kbyte = GRAPHENE_BLOCKCHAIN_PRECISION;
      };

      asset fee;
      account_id_type account;

      /// New owner authority (may contain PQ key variants).
      optional<authority> owner;
      /// New active authority (may contain PQ key variants).
      optional<authority> active;
      /// New memo key (may be PQ variant).
      optional<pq_kem_key_type> new_memo_key;
      /// When true, address authorities are migrated to key_auths derived from
      /// the replacement keys. When false and address_auths are present, the
      // operation is refused.
      bool migrate_address_auths = false;

      /// Replacement public keys (with preserved weights) that replace
      /// address_auths when migrate_address_auths is true. Keys are PQ variants
      /// inserted into pq_key_auths (never classical key_auths) so accounts
      /// remain PQ-spendable after sunset.
      std::vector< std::pair< pq_public_key_type, weight_type > > address_keys;

      account_id_type fee_payer()const { return account; }
      void       validate()const;
      share_type calculate_fee( const fee_params_t& k )const;

      /// A memo-key rotation is an authority change to the PQ memo registry
      /// anchor and therefore requires owner authority, not active authority.
      bool is_owner_update()const { return owner.valid() || new_memo_key.valid(); }

      void get_required_owner_authorities( flat_set<account_id_type>& a )const
      { if( is_owner_update() ) a.insert( account ); }

      void get_required_active_authorities( flat_set<account_id_type>& a )const
      { if( !is_owner_update() ) a.insert( account ); }
   };

   /**
    * @brief This operation is used to whitelist and blacklist accounts, primarily for transacting in whitelisted assets
    * @ingroup operations
    *
    * Accounts can freely specify opinions about other accounts, in the form of either whitelisting or blacklisting
    * them. This information is used in chain validation only to determine whether an account is authorized to transact
    * in an asset type which enforces a whitelist, but third parties can use this information for other uses as well,
    * as long as it does not conflict with the use of whitelisted assets.
    *
    * An asset which enforces a whitelist specifies a list of accounts to maintain its whitelist, and a list of
    * accounts to maintain its blacklist. In order for a given account A to hold and transact in a whitelisted asset S,
    * A must be whitelisted by at least one of S's whitelist_authorities and blacklisted by none of S's
    * blacklist_authorities. If A receives a balance of S, and is later removed from the whitelist(s) which allowed it
    * to hold S, or added to any blacklist S specifies as authoritative, A's balance of S will be frozen until A's
    * authorization is reinstated.
    *
    * This operation requires authorizing_account's signature, but not account_to_list's. The fee is paid by
    * authorizing_account.
    */
   struct account_whitelist_operation : public base_operation
   {
      struct fee_params_t { share_type fee = 300000; };
      enum account_listing {
         no_listing = 0x0, ///< No opinion is specified about this account
         white_listed = 0x1, ///< This account is whitelisted, but not blacklisted
         black_listed = 0x2, ///< This account is blacklisted, but not whitelisted
         white_and_black_listed = white_listed | black_listed ///< This account is both whitelisted and blacklisted
      };

      /// Paid by authorizing_account
      asset           fee;
      /// The account which is specifying an opinion of another account
      account_id_type authorizing_account;
      /// The account being opined about
      account_id_type account_to_list;
      /// The new white and blacklist status of account_to_list, as determined by authorizing_account
      /// This is a bitfield using values defined in the account_listing enum
      uint8_t new_listing = no_listing;
      extensions_type extensions;

      account_id_type fee_payer()const { return authorizing_account; }
      void validate()const { FC_ASSERT( fee.amount >= 0 ); FC_ASSERT(new_listing < 0x4); }
   };

   /**
    * @brief Manage an account's membership status
    * @ingroup operations
    *
    * This operation is used to upgrade an account to a member, or renew its subscription. If an account which is an
    * unexpired annual subscription member publishes this operation with @ref upgrade_to_lifetime_member set to false,
    * the account's membership expiration date will be pushed backward one year. If a basic account publishes it with
    * @ref upgrade_to_lifetime_member set to false, the account will be upgraded to a subscription member with an
    * expiration date one year after the processing time of this operation.
    *
    * Any account may use this operation to become a lifetime member by setting @ref upgrade_to_lifetime_member to
    * true. Once an account has become a lifetime member, it may not use this operation anymore.
    */
   struct account_upgrade_operation : public base_operation
   {
      struct fee_params_t {
         uint64_t membership_annual_fee   =  2000 * GRAPHENE_BLOCKCHAIN_PRECISION;
         uint64_t membership_lifetime_fee = 10000 * GRAPHENE_BLOCKCHAIN_PRECISION; ///< the cost to upgrade to a lifetime member
      };

      asset             fee;
      /// The account to upgrade; must not already be a lifetime member
      account_id_type   account_to_upgrade;
      /// If true, the account will be upgraded to a lifetime member; otherwise, it will add a year to the subscription
      bool              upgrade_to_lifetime_member = false;
      extensions_type   extensions;

      account_id_type fee_payer()const { return account_to_upgrade; }
      void       validate()const;
      share_type calculate_fee( const fee_params_t& k )const;
   };

   /**
    * @brief transfers the account to another account while clearing the white list
    * @ingroup operations
    *
    * In theory an account can be transferred by simply updating the authorities, but that kind
    * of transfer lacks semantic meaning and is more often done to rotate keys without transferring
    * ownership.   This operation is used to indicate the legal transfer of title to this account and
    * a break in the operation history.
    *
    * The account_id's owner/active/voting/memo authority should be set to new_owner
    *
    * This operation will clear the account's whitelist statuses, but not the blacklist statuses.
    */
   struct account_transfer_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 500 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset           fee;
      account_id_type account_id;
      account_id_type new_owner;
      extensions_type extensions;

      account_id_type fee_payer()const { return account_id; }
      void        validate()const;
   };

   /**
    *  @brief Recovery commitment with contest freeze (BSIP-150, Fork 2).
    *
    *  Submits a recovery commitment for an account with an active protected
    *  profile. The commitment enters a contest period during which the
    *  current owner or any guardian can contest. If uncontested, the new
    *  owner authority takes effect. Recovery MUST NOT rest on classical
    *  proof of possession (spec 4.11).
    *
    *  Gated behind pq_protected_profile_active chain parameter.
    */
   struct recovery_commitment_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 1000 * GRAPHENE_BLOCKCHAIN_PRECISION; uint32_t price_per_kbyte = GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset           fee;
      account_id_type account;           // account being recovered
      fc::sha256      commitment;        // SHA-256 of new owner authority
      optional<public_key_type> recovery_key;  // key used to sign recovery proof
      vector<account_id_type> guardian_approvals; // guardian quorum approvals
      time_point_sec  expiration;
      extensions_type extensions;

      account_id_type fee_payer()const { return account; }
      void        validate()const;
      share_type  calculate_fee( const fee_params_t& k )const;
   };

} } // graphene::protocol

FC_REFLECT(graphene::protocol::account_options, (memo_key)(voting_account)(num_witness)(num_committee)(votes)(extensions)(pq_memo_key)(pq_protected_profile)(commitment_mode)(commitment)(commitment_ref) )
FC_REFLECT(graphene::protocol::protected_profile, (owner_change_delay_sec)(recovery_contest_period_sec)(guardians)(vault_mode)(light_profile) )
FC_REFLECT(graphene::protocol::recovery_commitment_operation::fee_params_t, (fee)(price_per_kbyte) )
FC_REFLECT(graphene::protocol::recovery_commitment_operation, (fee)(account)(commitment)(recovery_key)(guardian_approvals)(expiration)(extensions) )
FC_REFLECT_ENUM( graphene::protocol::account_whitelist_operation::account_listing,
                (no_listing)(white_listed)(black_listed)(white_and_black_listed))

FC_REFLECT(graphene::protocol::account_create_operation::ext, (null_ext)(owner_special_authority)(active_special_authority)(buyback_options) )
FC_REFLECT_TYPENAME(graphene::protocol::extension<graphene::protocol::account_create_operation::ext>)
FC_REFLECT( graphene::protocol::account_create_operation,
            (fee)(registrar)
            (referrer)(referrer_percent)
            (name)(owner)(active)(options)(extensions)
          )

FC_REFLECT(graphene::protocol::account_update_operation::ext, (null_ext)(owner_special_authority)(active_special_authority) )
FC_REFLECT_TYPENAME(graphene::protocol::extension<graphene::protocol::account_update_operation::ext>)
FC_REFLECT( graphene::protocol::account_update_operation,
            (fee)(account)(owner)(active)(new_options)(extensions)
          )

FC_REFLECT( graphene::protocol::account_migrate_pq_operation,
            (fee)(account)(owner)(active)(new_memo_key)(migrate_address_auths)(address_keys)
          )

FC_REFLECT( graphene::protocol::account_migrate_pq_operation::fee_params_t, (fee)(price_per_kbyte) )

FC_REFLECT( graphene::protocol::account_upgrade_operation,
            (fee)(account_to_upgrade)(upgrade_to_lifetime_member)(extensions) )

FC_REFLECT( graphene::protocol::account_whitelist_operation, (fee)(authorizing_account)(account_to_list)(new_listing)(extensions))

FC_REFLECT( graphene::protocol::account_create_operation::fee_params_t, (basic_fee)(premium_fee)(price_per_kbyte) )
FC_REFLECT( graphene::protocol::account_whitelist_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::account_update_operation::fee_params_t, (fee)(price_per_kbyte) )
FC_REFLECT( graphene::protocol::account_upgrade_operation::fee_params_t, (membership_annual_fee)(membership_lifetime_fee) )
FC_REFLECT( graphene::protocol::account_transfer_operation::fee_params_t, (fee) )

FC_REFLECT( graphene::protocol::account_transfer_operation, (fee)(account_id)(new_owner)(extensions) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_options )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_create_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_whitelist_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_update_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_upgrade_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_transfer_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_create_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_whitelist_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_update_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_upgrade_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_transfer_operation )
