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

#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/fee_schedule.hpp>

#include <fc/io/raw.hpp>
#include <fc/uint128.hpp>

namespace graphene { namespace protocol {

uint64_t base_operation::calculate_data_fee( uint64_t bytes, uint64_t price_per_kbyte )
{
   auto result = (fc::uint128_t(bytes) * price_per_kbyte) / 1024;
   FC_ASSERT( result <= GRAPHENE_MAX_SHARE_SUPPLY );
   return static_cast<uint64_t>(result);
}

fc::optional< fc::future<void> > base_operation::validate_parallel( uint32_t skip )const
{
   validate();
   return fc::optional< fc::future<void> >();
}

void balance_claim_operation::validate()const
{
   FC_ASSERT( fee == asset() );
   FC_ASSERT( balance_owner_key != public_key_type() );
}

/**
 * @brief Used to validate operations in a polymorphic manner
 */
struct operation_validator
{
   typedef void result_type;
   template<typename T>
   void operator()( const T& v )const { v.validate(); }
};

struct operation_get_required_auth
{
   using result_type = void;

   flat_set<account_id_type>& active;
   flat_set<account_id_type>& owner;
   vector<authority>&         other;
   bool                       ignore_custom_op_reqd_auths;


   operation_get_required_auth( flat_set<account_id_type>& a,
                                flat_set<account_id_type>& own,
                                vector<authority>& oth,
                                bool ignore_custom_operation_required_auths )
       : active( a ), owner( own ), other( oth ),
         ignore_custom_op_reqd_auths( ignore_custom_operation_required_auths )
   {}

   template<typename T>
   void operator()( const T& v ) const {
      if( v.fee_payer() != account_id_type() )
         active.insert( v.fee_payer() );
      v.get_required_active_authorities( active );
      v.get_required_owner_authorities( owner );
      v.get_required_authorities( other );
   }

   void operator()( const custom_operation& op ) const {
      active.insert( op.fee_payer() );
      if( !ignore_custom_op_reqd_auths ) {
         op.get_required_active_authorities( active );
         op.get_required_owner_authorities( owner );
         op.get_required_authorities( other );
      }
   }
};

void operation_validate( const operation& op )
{
   op.visit( operation_validator() );
}

void operation_get_required_authorities( const operation& op,
                                         flat_set<account_id_type>& active,
                                         flat_set<account_id_type>& owner,
                                         vector<authority>& other,
                                         bool ignore_custom_operation_required_auths )
{
   op.visit( operation_get_required_auth( active, owner, other, ignore_custom_operation_required_auths ) );
}

void attest_anchor_operation::validate()const
{
   FC_ASSERT( witness != account_id_type(), "witness must not be null" );
   FC_ASSERT( anchor_id != object_id_type(), "anchor_id must not be null" );
   FC_ASSERT( !signature.empty(), "signature must not be empty" );
}

void dispute_anchor_operation::validate()const
{
   FC_ASSERT( disputing_account != account_id_type(), "disputing_account must not be null" );
   FC_ASSERT( anchor_id != object_id_type(), "anchor_id must not be null" );
   FC_ASSERT( object_id != object_id_type(), "object_id must not be null" );
   FC_ASSERT( !canonical_bytes.empty(), "canonical_bytes must not be empty" );
}

} } // namespace graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::generic_operation_result )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::generic_exchange_operation_result )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::extendable_operation_result_dtl )

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::op_wrapper )

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::attest_anchor_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_anchor_operation )

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::attest_anchor_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_anchor_operation::fee_params_t )
