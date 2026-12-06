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

#include <graphene/protocol/operations.hpp>

#include <map>

namespace graphene { namespace chain {

   class database;
   class proposal_object;
   class witness_object;
   class account_object;

   /// PQ-C section 6 / PQ-C-1 section 4: the history anchor comes at least this long after
   /// HF-PQ1, so that its producer has the state hash from the snapshot (about 5 s of hashing
   /// for mainnet's state, more than a block interval) instead of computing it in its slot
   constexpr uint32_t pq_history_anchor_delay = 10 * 60;

   /// PQ-B section 3: review period of the fast path for disabling lattice schemes
   /// (decided in plan section 13 Q3)
   constexpr uint32_t pq_fast_path_review_period = 24 * 60 * 60;

   /**
    * PQ-B section 3: true if @p ops is a single committee_member_update_global_parameters_operation
    * whose only difference to @p in_force is that it adds lattice scheme ids to
    * disabled_pq_schemes.
    */
   bool is_pq_fast_path_disable( const protocol::chain_parameters& in_force,
                                 const vector<protocol::operation>& ops );

   /// The parameters a committee proposal is compared against: the pending ones if any
   const protocol::chain_parameters& pq_parameters_in_force( const database& db );

   /// BSIP PQ-C sections 1, 2 and 5: an operation that is delayed instead of applied
   struct pq_delayed_change
   {
      account_id_type account;     ///< the account whose authority changes
      uint32_t        delay = 0;   ///< seconds
      bool            is_owner = false;
      bool            is_vault = false;   ///< PQ-D section 8: a vault operation, not an authority change
   };

   /// The delay of @p op, or nothing if it applies immediately (before HF-PQ1, other operations,
   /// exempt accounts)
   fc::optional<pq_delayed_change> pq_classify_change( const database& db, const protocol::operation& op );

   /// PQ-C section 4: blocks that must follow the submission, ceil(0.9 * delay / block_interval)
   uint32_t pq_min_blocks_for_delay( uint32_t delay, uint8_t block_interval );

   /// PQ-B section 3: at least 2/3 of the active witnesses and 2/3 of the active committee members
   /// approved @p proposal (with their accounts)
   bool has_pq_fast_path_approvals( const database& db, const proposal_object& proposal );

   /// BSIP PQ-F sections 1.4 and 2.6: memo and HTLC rules of HF-PQ2 and HF-PQ3 for @p op at
   /// block time @p now (no v1 memos and only SHA-256 HTLCs after HF-PQ2; no ECDH memo
   /// components after HF-PQ3)
   void pq_check_sunset_rules( const protocol::operation& op, fc::time_point_sec now );

   /// BSIP PQ-F section 1.1: after HF-PQ2 a new owner or active authority must be dual-family
   /// (PQ-A section 6). @p what names the authority in the error message.
   void pq_check_new_authority( const database& db, const protocol::authority& auth, const char* what );

   /// BSIP PQ-E section 3: @p memo must be readable with the current memo_pq_key of @p to, with
   /// exactly the components of that key (no downgrade); not allowed before HF-PQ1
   void pq_check_memo_v2_recipient( const database& db, const memo_data_v2& memo, const account_object& to );

   /// BSIP PQ-C section 7: from this time witnesses need post-quantum signing keys to be
   /// scheduled, and committee members a dual-family owner for their approvals to count
   fc::time_point_sec pq_liveness_time();

   /// PQ-A section 6: the owner authority of @p account is dual-family
   bool pq_owner_is_dual_family( const database& db, const account_object& account );

   /// BSIP PQ-D section 9: an active authority of ML-DSA-65 keys only
   bool is_light_profile_authority( const protocol::authority& auth );

   /// BSIP PQ-F section 1.1 for a new active authority of @p account: dual-family, or the light
   /// profile (PQ-D section 9) if the account has a confirmed recovery commitment and
   /// @p owner_after is dual-family
   void pq_check_new_active_authority( const database& db, const account_object& account,
                                       const protocol::authority& active, const protocol::authority& owner_after );

   /// BSIP PQ-F section 1.3: @p w has a signing key of every post-quantum family that still has
   /// a scheme not in @p disabled
   bool pq_witness_is_dual_family( const witness_object& w, const flat_set<uint8_t>& disabled );

   /// BSIP PQ-C section 7: @p w has at least one post-quantum signing key of a scheme not in
   /// @p disabled
   bool pq_witness_has_pq_keys( const witness_object& w, const flat_set<uint8_t>& disabled );

   /// BSIP PQ-C section 7: the account approvals of a proposal that count. From
   /// pq_liveness_time(), approvals of committee members without a dual-family owner authority
   /// are dropped for proposals that need the committee account.
   flat_set<account_id_type> pq_counted_approvals( const database& db, const proposal_object& proposal,
                                                   const flat_set<account_id_type>& approvals );

   /**
    * BSIP PQ-B section 4: the owner and active authorities used for signature checking. While
    * schemes are disabled (after HF-PQ1), a dual-family authority with keys of a disabled scheme
    * is replaced by pq_remaining_family_authority(); every other authority is the stored one.
    * Pointers stay valid while the view exists.
    */
   class pq_authority_view
   {
      public:
         explicit pq_authority_view( const database& db );
         const protocol::authority* active( account_id_type id );
         const protocol::authority* owner( account_id_type id );
      private:
         const protocol::authority* get( account_id_type id, bool owner );
         const database&   _db;
         flat_set<uint8_t> _disabled;
         uint32_t          _max_depth = 0;
         std::map< std::pair<account_id_type, bool>, fc::optional<protocol::authority> > _reduced;
   };

   /// BSIP PQ-B section 4: @p account lost a post-quantum family through a disable (its owner or
   /// active authority is checked as pq_remaining_family_authority())
   bool pq_account_lost_family( const database& db, const account_object& account );

   /// BSIP PQ-B section 4: a single-family account whose owner and active authorities both need
   /// keys of disabled schemes is frozen until it recovers (PQ-D); canary accounts are exempt
   bool pq_account_frozen_by_disable( const database& db, const account_object& account );

} } // graphene::chain
