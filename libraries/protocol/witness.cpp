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
#include <graphene/protocol/witness.hpp>

#include <fc/io/raw.hpp>
#include <fc/crypto/mldsa.hpp>

namespace graphene { namespace protocol {

void witness_create_operation::validate() const
{
   FC_ASSERT(fee.amount >= 0);
   FC_ASSERT(url.size() < GRAPHENE_MAX_URL_LENGTH );

   // Arena R3-PV-07: validate new_pq_signing_key when set.
   // Only ML-DSA-87 (tag 0) with exactly ML_DSA_87_PUBLIC_KEY_SIZE bytes is accepted.
   // Tags 2/3 keys would cause blocks to be rejected after activation with no error at registration.
   if( new_pq_signing_key.value.valid() )
   {
      FC_ASSERT( new_pq_signing_key.value->which() == 0,
                 "witness PQ signing key must be ML-DSA-87 (tag 0)" );
      FC_ASSERT( new_pq_signing_key.value->data().size() == fc::ML_DSA_87_PUBLIC_KEY_SIZE,
                 "witness PQ signing key must be exactly ML_DSA_87_PUBLIC_KEY_SIZE bytes" );
   }
}

void witness_update_operation::validate() const
{
   FC_ASSERT(fee.amount >= 0);
   if( new_url.valid() )
       FC_ASSERT(new_url->size() < GRAPHENE_MAX_URL_LENGTH );

   // Arena R3-PV-07: validate new_pq_signing_key when set.
   if( new_pq_signing_key.value.valid() )
   {
      FC_ASSERT( new_pq_signing_key.value->which() == 0,
                 "witness PQ signing key must be ML-DSA-87 (tag 0)" );
      FC_ASSERT( new_pq_signing_key.value->data().size() == fc::ML_DSA_87_PUBLIC_KEY_SIZE,
                 "witness PQ signing key must be exactly ML_DSA_87_PUBLIC_KEY_SIZE bytes" );
   }
}

} } // graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::witness_create_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::witness_update_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::witness_create_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::witness_update_operation )
