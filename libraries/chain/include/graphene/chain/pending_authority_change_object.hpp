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
#include <graphene/protocol/operations.hpp>

#include <boost/multi_index/composite_key.hpp>

namespace graphene { namespace chain {

/**
 * @brief A delayed authority change (BSIP PQ-C section 3)
 * @ingroup object
 * @ingroup protocol
 *
 * The operation was evaluated and its fee paid when it was submitted. It is applied (with no
 * fee) when both effective_time and effective_block_num are reached (section 4), unless it is
 * cancelled first. Until then the old authorities stay valid.
 */
class pending_authority_change_object : public abstract_object<pending_authority_change_object,
                                                               protocol_ids, pending_authority_change_object_type>
{
   public:
      account_id_type  account;               ///< The account whose authority changes
      operation        op;                    ///< The delayed operation, with zero fee
      time_point_sec   submitted_time;
      uint32_t         submitted_block = 0;
      time_point_sec   effective_time;        ///< submitted_time + delay
      uint32_t         effective_block_num = 0; ///< submitted_block + ceil(0.9 * delay / block_interval)
      bool             is_owner_change = false;
      /// No post-quantum signature authorised the submission (cancelled at the ECDSA sunset,
      /// PQ-F section 2). Always true for changes from proposals.
      bool             signed_by_ecdsa_only = true;
      /// BSIP PQ-D section 8: an operation of a vault account (own limit, not an authority change)
      bool             is_vault_operation = false;
};

struct by_account;
struct by_effective_time;

using pending_authority_change_multi_index_type = multi_index_container<
   pending_authority_change_object,
   indexed_by<
      ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
      ordered_unique< tag<by_account>,
         composite_key< pending_authority_change_object,
            member< pending_authority_change_object, account_id_type, &pending_authority_change_object::account >,
            member< object, object_id_type, &object::id >
         >
      >,
      ordered_unique< tag<by_effective_time>,
         composite_key< pending_authority_change_object,
            member< pending_authority_change_object, time_point_sec, &pending_authority_change_object::effective_time >,
            member< object, object_id_type, &object::id >
         >
      >
   >
>;

using pending_authority_change_index = generic_index<pending_authority_change_object,
                                                     pending_authority_change_multi_index_type>;

} } // graphene::chain

MAP_OBJECT_ID_TO_TYPE( graphene::chain::pending_authority_change_object )

FC_REFLECT_TYPENAME( graphene::chain::pending_authority_change_object )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::pending_authority_change_object )
