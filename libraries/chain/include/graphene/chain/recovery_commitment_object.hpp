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

#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/db/object.hpp>
#include <graphene/db/generic_index.hpp>
#include <boost/multi_index_container.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>

namespace graphene { namespace chain {

   class recovery_commitment_object : public abstract_object<recovery_commitment_object,
                                                   implementation_ids, recovery_commitment_object_type>
   {
      public:
         graphene::protocol::account_id_type account;
         fc::sha256 commitment;                  // SHA-256 of new owner authority
         optional<graphene::protocol::pq_public_key_type> recovery_key; // PQ key for recovery proof
         vector<graphene::protocol::account_id_type> guardian_approvals; // guardian quorum
         time_point_sec expiration;
         time_point_sec created_at;

         recovery_commitment_object() {}
   };

} } // graphene::chain

FC_REFLECT( graphene::chain::recovery_commitment_object,
            (account)(commitment)(recovery_key)(guardian_approvals)(expiration)(created_at) )

namespace graphene { namespace chain {

   using recovery_commitment_object_multi_index_type = boost::multi_index_container<
      recovery_commitment_object,
      indexed_by<
         ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
         ordered_unique< tag<by_account>, member< recovery_commitment_object, protocol::account_id_type, &recovery_commitment_object::account > >
      >
   >;

   using recovery_commitment_index = generic_index< recovery_commitment_object, recovery_commitment_object_multi_index_type >;

} } // graphene::chain

MAP_OBJECT_ID_TO_TYPE( graphene::chain::recovery_commitment_object )