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

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/chain/types.hpp>
#include <graphene/db/object.hpp>

namespace graphene { namespace chain {

   /**
    * Post-quantum state that is not a committee parameter (BSIP PQ-B section 5)
    */
   struct pq_global_state
   {
      /// canary account -> canary id (fc::pq scheme id, or pq_canary_secp256k1)
      flat_map<account_id_type, uint8_t> canary_accounts;
      /// canary id -> block number at which its effect applies
      flat_map<uint8_t, uint32_t>        pending_canaries;
      /// canaries whose effect has applied; fallen post-quantum canaries stay disabled whatever
      /// the committee sets
      flat_set<uint8_t>                  fallen_canaries;

      /// Emergency ECDSA sunset (PQ-F section 3) triggered by the secp256k1 canary
      bool ecdsa_sunset()const { return fallen_canaries.count( protocol::pq_canary_secp256k1 ) > 0; }
   };

   /**
    * @class global_property_object
    * @brief Maintains global state information (committee_member list, current fees)
    * @ingroup object
    * @ingroup implementation
    *
    * This is an implementation detail. The values here are set by committee_members to tune the blockchain parameters.
    */
   class global_property_object : public graphene::db::abstract_object<global_property_object,
                                            implementation_ids, impl_global_property_object_type>
   {
      public:
         chain_parameters           parameters;
         optional<chain_parameters> pending_parameters;

         uint32_t                           next_available_vote_id = 0;
         vector<committee_member_id_type>   active_committee_members; // updated once per maintenance interval
         flat_set<witness_id_type>          active_witnesses; // updated once per maintenance interval
         pq_global_state                    pq_state; // BSIP PQ-B section 5, from HF-PQ1
         // n.b. witness scheduling is done by witness_schedule object
   };

   /**
    * @class dynamic_global_property_object
    * @brief Maintains global state information (committee_member list, current fees)
    * @ingroup object
    * @ingroup implementation
    *
    * This is an implementation detail. The values here are calculated during normal chain operations and reflect the
    * current values of global blockchain properties.
    */
   class dynamic_global_property_object : public abstract_object<dynamic_global_property_object,
                                                    implementation_ids, impl_dynamic_global_property_object_type>
   {
      public:
         uint32_t          head_block_number = 0;
         block_id_type     head_block_id;
         time_point_sec    time;
         witness_id_type   current_witness;
         time_point_sec    next_maintenance_time;
         time_point_sec    last_vote_tally_time;
         time_point_sec    last_budget_time;
         share_type        witness_budget;
         share_type        total_pob;
         share_type        total_inactive;
         uint32_t          accounts_registered_this_interval = 0;
         /**
          *  Every time a block is missed this increases by
          *  RECENTLY_MISSED_COUNT_INCREMENT,
          *  every time a block is found it decreases by
          *  RECENTLY_MISSED_COUNT_DECREMENT.  It is
          *  never less than 0.
          */
         uint32_t          recently_missed_count = 0;

         /**
          * The current absolute slot number.  Equal to the total
          * number of slots since genesis.  Also equal to the total
          * number of missed slots plus head_block_number.
          */
         uint64_t                current_aslot = 0;

         /**
          * used to compute witness participation.
          */
         fc::uint128_t recent_slots_filled;

         /**
          * dynamic_flags specifies chain state properties that can be
          * expressed in one bit.
          */
         uint32_t dynamic_flags = 0;

         uint32_t last_irreversible_block_num = 0;

         /// BSIP PQ-C section 6: the history tree over the ids of blocks 1 .. head_block_number
         /// (pq_history_append()), until the anchor block; empty afterwards
         vector<fc::sha256>      pq_history_frontier;
         /// PQ-C section 6: the root anchored in the history anchor block, once it is applied
         optional<fc::sha256>    pq_v1_history_root;
         /// BSIP PQ-C-1: hash of the state at the end of the last block before HF-PQ1, computed
         /// when the first block at or after HF-PQ1 is applied (database::compute_pq_state_hash())
         optional<fc::sha256>    pq_state_hash;

         enum dynamic_flag_bits
         {
            /**
             * If maintenance_flag is set, then the head block is a
             * maintenance block.  This means
             * get_time_slot(1) - head_block_time() will have a gap
             * due to maintenance duration.
             *
             * This flag answers the question, "Was maintenance
             * performed in the last call to apply_block()?"
             */
            maintenance_flag = 0x01
         };
   };
}}

MAP_OBJECT_ID_TO_TYPE(graphene::chain::dynamic_global_property_object)
MAP_OBJECT_ID_TO_TYPE(graphene::chain::global_property_object)

FC_REFLECT( graphene::chain::pq_global_state, (canary_accounts)(pending_canaries)(fallen_canaries) )
FC_REFLECT_TYPENAME( graphene::chain::dynamic_global_property_object )
FC_REFLECT_TYPENAME( graphene::chain::global_property_object )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::dynamic_global_property_object )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::global_property_object )
