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

   class pq_recovery_object;

   /// BSIP PQ-D section 3
   class account_recovery_evaluator : public evaluator<account_recovery_evaluator>
   {
   public:
      using operation_type = account_recovery_operation;

      void_result do_evaluate( const account_recovery_operation& op );
      object_id_type do_apply( const account_recovery_operation& op );
   };

   /// BSIP PQ-D section 4
   class recovery_contest_evaluator : public evaluator<recovery_contest_evaluator>
   {
   public:
      using operation_type = recovery_contest_operation;

      void_result do_evaluate( const recovery_contest_operation& op );
      void_result do_apply( const recovery_contest_operation& op );

      const pq_recovery_object* _recovery = nullptr;
   };

   /// BSIP PQ-D section 4
   class recovery_withdraw_evaluator : public evaluator<recovery_withdraw_evaluator>
   {
   public:
      using operation_type = recovery_withdraw_operation;

      void_result do_evaluate( const recovery_withdraw_operation& op );
      void_result do_apply( const recovery_withdraw_operation& op );

      const pq_recovery_object* _recovery = nullptr;
   };

   class pending_change_recovery_evaluator : public evaluator<pending_change_recovery_evaluator>
   {
   public:
      using operation_type = pending_change_recovery_operation;

      void_result do_evaluate( const pending_change_recovery_operation& op );
      void_result do_apply( const pending_change_recovery_operation& op );

      const pending_authority_change_object* _change = nullptr;
   };

   class sentinel_cancel_evaluator : public evaluator<sentinel_cancel_evaluator>
   {
   public:
      using operation_type = sentinel_cancel_operation;

      void_result do_evaluate( const sentinel_cancel_operation& op );
      void_result do_apply( const sentinel_cancel_operation& op );

      const pending_authority_change_object* _change = nullptr;
   };

   class sentinel_freeze_evaluator : public evaluator<sentinel_freeze_evaluator>
   {
   public:
      using operation_type = sentinel_freeze_operation;

      void_result do_evaluate( const sentinel_freeze_operation& op );
      object_id_type do_apply( const sentinel_freeze_operation& op );
   };

   class pq_sentinel_freeze_object;
   class sentinel_freeze_confirm_evaluator : public evaluator<sentinel_freeze_confirm_evaluator>
   {
   public:
      using operation_type = sentinel_freeze_confirm_operation;

      void_result do_evaluate( const sentinel_freeze_confirm_operation& op );
      void_result do_apply( const sentinel_freeze_confirm_operation& op );

      const pq_sentinel_freeze_object* _freeze = nullptr;
   };

   class dispute_resolve_evaluator : public evaluator<dispute_resolve_evaluator>
   {
   public:
      using operation_type = dispute_resolve_operation;

      void_result do_evaluate( const dispute_resolve_operation& op );
      void_result do_apply( const dispute_resolve_operation& op );

      const pq_recovery_object* _recovery = nullptr;
   };

} } // graphene::chain
