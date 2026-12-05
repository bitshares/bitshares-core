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
#include <graphene/chain/pq_evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/witness_object.hpp>

namespace graphene { namespace chain {

void_result pending_change_cancel_evaluator::do_evaluate( const pending_change_cancel_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   _change = &op.change( d );
   FC_ASSERT( _change->account == op.account, "The pending change belongs to another account" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result pending_change_cancel_evaluator::do_apply( const pending_change_cancel_operation& op )
{ try {
   db().remove( *_change );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result witness_update_pq_keys_evaluator::do_evaluate( const witness_update_pq_keys_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   FC_ASSERT( op.witness( d ).witness_account == op.witness_account, "The witness belongs to another account" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result witness_update_pq_keys_evaluator::do_apply( const witness_update_pq_keys_operation& op )
{ try {
   database& d = db();
   d.modify( op.witness( d ), [&op]( witness_object& w ) {
      w.pq_signing_keys = op.pq_signing_keys;
   } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_commitment_confirm_evaluator::do_evaluate( const recovery_commitment_confirm_operation& op )
{ try {
   const database& d = db();
   FC_ASSERT( HARDFORK_PQ1_PASSED( d.head_block_time() ), "Not allowed until HF-PQ1" );
   const account_object& a = op.account( d );
   FC_ASSERT( is_set( a.recovery_commitment ) && !a.recovery_confirmed, "No unconfirmed recovery commitment" );
   const auto get_active = [&d]( account_id_type id ) -> const authority* {
      const auto* acc = d.find( id );
      return acc ? &acc->active : nullptr;
   };
   FC_ASSERT( is_dual_family_authority( a.owner, get_active, d.get_global_properties().parameters.max_authority_depth ),
              "Only a dual-family owner authority can confirm a recovery commitment" );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result recovery_commitment_confirm_evaluator::do_apply( const recovery_commitment_confirm_operation& op )
{ try {
   database& d = db();
   d.modify( op.account( d ), []( account_object& a ) { a.recovery_confirmed = true; } );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

} } // graphene::chain
