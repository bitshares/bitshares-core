/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Anchor evaluators for Prunable Witness Nodes (§5 of BSIP).
 */

#pragma once

#include <graphene/chain/evaluator.hpp>

namespace graphene { namespace chain {

   class state_anchor_object;
   class witness_object;
   class witness_schedule_object;

   /**
    * @brief A witness attests to an anchor record by signing its hash.
    * Once 2/3 of the active witness schedule has attested, the anchor
    * is final (§5.1).
    */
   class attest_anchor_evaluator : public evaluator<attest_anchor_evaluator>
   {
      public:
         typedef protocol::attest_anchor_operation operation_type;

         void_result do_evaluate( const protocol::attest_anchor_operation& op );
         object_id_type do_apply( const protocol::attest_anchor_operation& op );

         const state_anchor_object* _anchor = nullptr;
         const witness_schedule_object* _schedule = nullptr;
   };

   /**
    * @brief A dispute against an anchor, objectively checkable without
    * replaying the chain (§5.1). Valid dispute before pinning voids the
    * anchor; valid dispute after pinning is a hard stop.
    */
   class dispute_anchor_evaluator : public evaluator<dispute_anchor_evaluator>
   {
      public:
         typedef protocol::dispute_anchor_operation operation_type;

         void_result do_evaluate( const protocol::dispute_anchor_operation& op );
         object_id_type do_apply( const protocol::dispute_anchor_operation& op );

         const state_anchor_object* _anchor = nullptr;
   };

} } // graphene::chain
