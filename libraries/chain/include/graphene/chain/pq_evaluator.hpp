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

#include <graphene/chain/evaluator.hpp>

namespace graphene { namespace chain {

   class pending_authority_change_object;

   /// BSIP PQ-C section 3
   class pending_change_cancel_evaluator : public evaluator<pending_change_cancel_evaluator>
   {
   public:
      using operation_type = pending_change_cancel_operation;

      void_result do_evaluate( const pending_change_cancel_operation& op );
      void_result do_apply( const pending_change_cancel_operation& op );

      const pending_authority_change_object* _change = nullptr;
   };

   /// BSIP PQ-A section 5
   class witness_update_pq_keys_evaluator : public evaluator<witness_update_pq_keys_evaluator>
   {
   public:
      using operation_type = witness_update_pq_keys_operation;

      void_result do_evaluate( const witness_update_pq_keys_operation& op );
      void_result do_apply( const witness_update_pq_keys_operation& op );
   };

   /// BSIP PQ-D section 1
   class recovery_commitment_confirm_evaluator : public evaluator<recovery_commitment_confirm_evaluator>
   {
   public:
      using operation_type = recovery_commitment_confirm_operation;

      void_result do_evaluate( const recovery_commitment_confirm_operation& op );
      void_result do_apply( const recovery_commitment_confirm_operation& op );
   };

} } // graphene::chain
