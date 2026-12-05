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

namespace graphene { namespace chain {

   class database;
   class proposal_object;

   /// PQ-B section 3: review period of the fast path for disabling lattice schemes
   /// (open, plan section 13 Q3)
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

   /// PQ-B section 3: at least 2/3 of the active witnesses and 2/3 of the active committee members
   /// approved @p proposal (with their accounts)
   bool has_pq_fast_path_approvals( const database& db, const proposal_object& proposal );

} } // graphene::chain
