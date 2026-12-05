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

#include <graphene/chain/types.hpp>
#include <graphene/db/generic_index.hpp>
#include <graphene/protocol/authority.hpp>

#include <boost/multi_index/composite_key.hpp>

namespace graphene { namespace chain {

/**
 * @brief A pending account recovery (BSIP PQ-D sections 3 and 4)
 * @ingroup object
 * @ingroup protocol
 *
 * While it exists the account is frozen: no operation that needs one of its authorities is
 * accepted, except recovery_contest_operation. Unless contested, the new authorities take
 * effect when both effective_time and effective_block_num are reached (halt-safe as PQ-C
 * section 4).
 */
class pq_recovery_object : public abstract_object<pq_recovery_object, protocol_ids, pq_recovery_object_type>
{
   public:
      account_id_type  account;
      authority        new_owner;
      authority        new_active;
      time_point_sec   submitted_time;
      time_point_sec   effective_time;
      uint32_t         effective_block_num = 0;
      bool             contested = false;   ///< dispute freeze: waits for a withdrawal or the guardians
      /// BSIP PQ-D section 5: guardian votes during the dispute (true: accept the recovery)
      flat_map<account_id_type, bool> guardian_votes;
};

struct by_account;
struct by_effective_time;

using pq_recovery_multi_index_type = multi_index_container<
   pq_recovery_object,
   indexed_by<
      ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
      ordered_unique< tag<by_account>, member< pq_recovery_object, account_id_type, &pq_recovery_object::account > >,
      ordered_unique< tag<by_effective_time>,
         composite_key< pq_recovery_object,
            member< pq_recovery_object, time_point_sec, &pq_recovery_object::effective_time >,
            member< object, object_id_type, &object::id >
         >
      >
   >
>;

using pq_recovery_index = generic_index<pq_recovery_object, pq_recovery_multi_index_type>;

/**
 * @brief A sentinel freeze (BSIP PQ-D section 7)
 * @ingroup object
 * @ingroup protocol
 *
 * The account is frozen while the freeze is active: confirmed by the owner, or not yet
 * expired. Expired records are kept for pq_sentinel_freeze_window to enforce the per-sentinel
 * limit, then removed.
 */
class pq_sentinel_freeze_object : public abstract_object<pq_sentinel_freeze_object, protocol_ids,
                                                         pq_sentinel_freeze_object_type>
{
   public:
      account_id_type  account;
      account_id_type  sentinel;
      time_point_sec   frozen_at;
      time_point_sec   expires;
      bool             confirmed = false;

      bool is_active( time_point_sec now )const { return confirmed || now < expires; }
};

struct by_frozen_at;

using pq_sentinel_freeze_multi_index_type = multi_index_container<
   pq_sentinel_freeze_object,
   indexed_by<
      ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
      ordered_unique< tag<by_account>,
         composite_key< pq_sentinel_freeze_object,
            member< pq_sentinel_freeze_object, account_id_type, &pq_sentinel_freeze_object::account >,
            member< object, object_id_type, &object::id >
         >
      >,
      ordered_unique< tag<by_frozen_at>,
         composite_key< pq_sentinel_freeze_object,
            member< pq_sentinel_freeze_object, time_point_sec, &pq_sentinel_freeze_object::frozen_at >,
            member< object, object_id_type, &object::id >
         >
      >
   >
>;

using pq_sentinel_freeze_index = generic_index<pq_sentinel_freeze_object, pq_sentinel_freeze_multi_index_type>;

} } // graphene::chain

MAP_OBJECT_ID_TO_TYPE( graphene::chain::pq_recovery_object )
MAP_OBJECT_ID_TO_TYPE( graphene::chain::pq_sentinel_freeze_object )

FC_REFLECT_TYPENAME( graphene::chain::pq_recovery_object )
FC_REFLECT_TYPENAME( graphene::chain::pq_sentinel_freeze_object )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::pq_recovery_object )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::pq_sentinel_freeze_object )
