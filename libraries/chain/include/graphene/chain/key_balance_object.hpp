/*
 * Copyright (c) 2025 Contributors to the BitShares PQC Build Space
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

#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/asset.hpp>
#include <graphene/protocol/types.hpp>

#include <fc/time.hpp>

#include <boost/multi_index_container.hpp>
#include <boost/multi_index/ordered_index.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/composite_key.hpp>

#include <graphene/db/object_database.hpp>
#include <graphene/db/generic_index.hpp>

namespace graphene { namespace chain {
   using namespace graphene::protocol;

   /**
    * BTS-KA-1: Key Balance Object (protocol object space 1.23.x)
    *
    * Holds a balance of one asset at a post-quantum key hash. Created lazily
    * on first key_transfer to a (key hash, asset) pair. Merge-on-credit: at
    * most one live key_balance_object per (owner_hash, asset_id).
    *
    * Liquid balance — no vesting fields. Vesting needs an account object.
    */
   class key_balance_object : public abstract_object<key_balance_object,
                                                      protocol_ids, key_balance_object_type>
   {
      public:
         pq_key_hash_type   owner_hash;   // the PQ key hash this balance belongs to
         asset              balance;      // amount + asset_id
         time_point_sec     last_update;  // last credit/claim touch
         uint64_t           kdf_nonce = 0;// replay-protection nonce, incremented on every debit

         asset_id_type asset_type() const { return balance.asset_id; }
   };

   struct by_owner;

   using key_balance_multi_index_type = multi_index_container<
      key_balance_object,
      indexed_by<
         ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
         ordered_unique< tag<by_owner>, composite_key<
            key_balance_object,
            member<key_balance_object, pq_key_hash_type, &key_balance_object::owner_hash>,
            const_mem_fun<key_balance_object, asset_id_type, &key_balance_object::asset_type>
         > >
      >
   >;

   using key_balance_index = generic_index<key_balance_object, key_balance_multi_index_type>;

} } // graphene::chain

MAP_OBJECT_ID_TO_TYPE(graphene::chain::key_balance_object)

FC_REFLECT( graphene::chain::key_balance_object, (owner_hash)(balance)(last_update)(kdf_nonce) )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::key_balance_object )
