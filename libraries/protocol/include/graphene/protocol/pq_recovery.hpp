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
#pragma once
#pragma once

#include <graphene/protocol/base.hpp>

#include <fc/crypto/pq.hpp>
#include <fc/crypto/sha512.hpp>

namespace graphene { namespace protocol {

   /// BSIP PQ-D section 1: SHA-256(pk || salt) || SHA3-256(pk || salt) of a hidden
   /// SLH-DSA-SHAKE-256s recovery key (fc::pq::recovery_commitment), 64 bytes. fc::sha512 is
   /// only the 64-byte container (hex in JSON); no SHA-512 is involved. All zero means "none".
   using pq_recovery_commitment_type = fc::sha512;

   /// Converts the fc representation
   pq_recovery_commitment_type to_recovery_commitment( const fc::pq::recovery_commitment_type& c );

   /// The commitment of a revealed recovery key and salt
   pq_recovery_commitment_type recovery_commitment_of( const fc::pq::public_key& key, const fc::sha256& salt );

   /// true if @p c is not the all-zero value
   bool is_set( const pq_recovery_commitment_type& c );

   /**
    * @brief Confirm the recovery commitment that was set when the account was created
    * (BSIP PQ-D section 1, registrar backdoor protection)
    * @ingroup operations
    *
    * Requires the account's owner authority, which must be dual-family (PQ-A section 6). A
    * commitment set with account_update (an owner change) is confirmed already.
    */
   struct recovery_commitment_confirm_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset            fee;
      account_id_type  account;
      extensions_type  extensions;

      account_id_type fee_payer()const { return account; }
      void            validate()const override;
      void get_required_owner_authorities( flat_set<account_id_type>& a )const override { a.insert( account ); }
      void get_required_active_authorities( flat_set<account_id_type>& )const override {}
   };

   /// BSIP PQ-D section 3: shortest time between a recovery and its new authorities (hard floor)
   constexpr uint32_t pq_min_recovery_delay = 14 * 24 * 60 * 60;

   /**
    * @brief Start the recovery of an account with its hidden recovery key (BSIP PQ-D section 3)
    * @ingroup operations
    *
    * Reveals the SLH-DSA-SHAKE-256s recovery key and the salt of the account's confirmed
    * commitment. The recovery key must sign the (v2) transaction: the operation requires its key
    * commitment as an additional authority. The account's own authorities are not needed; any
    * account can pay the fee. The account is frozen at once; the new authorities take effect
    * after pq_min_recovery_delay unless the owner contests.
    */
   struct account_recovery_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 50 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset              fee;
      account_id_type    fee_paying_account;
      account_id_type    account;
      authority          new_owner;
      authority          new_active;
      fc::pq::public_key recovery_key;   ///< SLH-DSA-SHAKE-256s
      fc::sha256         salt;           ///< the 32-byte salt of the commitment
      extensions_type    extensions;

      account_id_type fee_payer()const { return fee_paying_account; }
      void            validate()const override;
      void get_required_authorities( vector<authority>& a )const override;
   };

   /**
    * @brief Contest a pending recovery, or withdraw the contest (BSIP PQ-D section 4)
    * @ingroup operations
    *
    * Needs the account's current owner authority, which must be dual-family. A contest stops
    * the recovery and keeps the account frozen (dispute freeze). Withdrawing the contest
    * completes the recovery at once.
    */
   struct recovery_contest_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset            fee;
      account_id_type  account;
      bool             withdraw_contest = false;
      extensions_type  extensions;

      account_id_type fee_payer()const { return account; }
      void            validate()const override;
      void get_required_owner_authorities( flat_set<account_id_type>& a )const override { a.insert( account ); }
      void get_required_active_authorities( flat_set<account_id_type>& )const override {}
   };

   /**
    * @brief The recovering side withdraws a pending recovery (BSIP PQ-D section 4)
    * @ingroup operations
    *
    * Signed by the recovery key like account_recovery_operation. The old owner keeps the
    * account; the recovery key is spent (section 6).
    */
   struct recovery_withdraw_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset              fee;
      account_id_type    fee_paying_account;
      account_id_type    account;
      fc::pq::public_key recovery_key;
      fc::sha256         salt;
      extensions_type    extensions;

      account_id_type fee_payer()const { return fee_paying_account; }
      void            validate()const override;
      void get_required_authorities( vector<authority>& a )const override;
   };

   /// BSIP PQ-D section 5: most guardians an account can have
   constexpr uint16_t pq_max_guardians = 10;

   /// BSIP PQ-D section 5: guardians that decide a dispute freeze, m of n. A threshold of 0 with no
   /// accounts means "no guardians".
   struct pq_guardians_type
   {
      uint16_t                   threshold = 0;
      flat_set<account_id_type>  accounts;

      bool is_set()const { return !accounts.empty(); }
   };

   /// Checks the limits of section 5 for the guardians of @p account
   void validate_guardians( const pq_guardians_type& g, account_id_type account );

   /**
    * @brief A guardian votes on the outcome of a dispute freeze (BSIP PQ-D section 5)
    * @ingroup operations
    *
    * Needs the guardian's active authority; the guardian's owner authority must be dual-family.
    * The dispute ends when @ref pq_guardians_type::threshold guardians of the account have voted
    * for the same outcome. A guardian may change its vote while the dispute lasts. Guardians
    * can only decide a contested recovery.
    */
   struct dispute_resolve_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset            fee;
      account_id_type  guardian;
      account_id_type  account;
      bool             accept_recovery = false;   ///< false: keep_owner, true: accept_recovery
      extensions_type  extensions;

      account_id_type fee_payer()const { return guardian; }
      void            validate()const override;
   };

   /**
    * @brief Virtual operation: a recovery ended (BSIP PQ-D sections 3, 4 and 6)
    * @ingroup operations
    *
    * accepted = true: the new authorities took effect; false: the recovery was withdrawn. The
    * recovery key is spent in both cases.
    */
   struct recovery_completed_operation : public base_operation
   {
      struct fee_params_t {};

      asset            fee;
      account_id_type  account;
      bool             accepted = false;

      account_id_type fee_payer()const { return account; }
      void            validate()const override { FC_ASSERT( !"virtual operation" ); }
      share_type      calculate_fee( const fee_params_t& )const { return 0; }
   };

} } // graphene::protocol

FC_REFLECT( graphene::protocol::recovery_commitment_confirm_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::recovery_commitment_confirm_operation, (fee)(account)(extensions) )
FC_REFLECT( graphene::protocol::account_recovery_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::account_recovery_operation,
            (fee)(fee_paying_account)(account)(new_owner)(new_active)(recovery_key)(salt)(extensions) )
FC_REFLECT( graphene::protocol::recovery_contest_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::recovery_contest_operation, (fee)(account)(withdraw_contest)(extensions) )
FC_REFLECT( graphene::protocol::recovery_withdraw_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::recovery_withdraw_operation,
            (fee)(fee_paying_account)(account)(recovery_key)(salt)(extensions) )
FC_REFLECT( graphene::protocol::pq_guardians_type, (threshold)(accounts) )
FC_REFLECT( graphene::protocol::dispute_resolve_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::dispute_resolve_operation, (fee)(guardian)(account)(accept_recovery)(extensions) )
FC_REFLECT( graphene::protocol::recovery_completed_operation::fee_params_t, )
FC_REFLECT( graphene::protocol::recovery_completed_operation, (fee)(account)(accepted) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_commitment_confirm_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_commitment_confirm_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_recovery_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::account_recovery_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_contest_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_contest_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_withdraw_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_withdraw_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_completed_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pq_guardians_type )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_resolve_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_resolve_operation )
