/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Anchor chain objects for Prunable Witness Nodes (§5 of BSIP).
 *
 * state_anchor_object aggregates witness attestations over an anchor record.
 * Once at least 2/3 of the active witness schedule at anchor_height has
 * signed, the anchor is considered final (§5.1).
 */

#pragma once

#include <graphene/protocol/anchor.hpp>
#include <graphene/protocol/operations.hpp>

#include <fc/container/flat.hpp>

#include <graphene/db/generic_index.hpp>
#include <graphene/chain/types.hpp>

#include <boost/multi_index/composite_key.hpp>

namespace graphene { namespace chain {

   using namespace graphene::db;

   // Forward declarations
   class state_anchor_object;

   // Anchor chaining hash (§4.3, P1-8).
   fc::sha256 anchor_record_hash(const protocol::anchor_record_v1& record);

   // Build a single authoritative anchor_record_v1 from chain state (§4.3).
   // Used by both block production (db_block.cpp) and maintenance (emit_state_anchor).
   protocol::anchor_record_v1 make_anchor_record(database& db);

   // Anchor challenge window: anchors are provisional for this many blocks
   // after creation (§5.2).
   constexpr uint32_t ANCHOR_CHALLENGE_WINDOW = 2880;

   /**
    * @class state_anchor_object
    * @ingroup object
    * @ingroup implementation
    *
    * Aggregates witness attestations over an anchor record. An anchor is
    * final once 2/3 of the active witness schedule at anchor_height has
    * signed (§5.1).
    */
   class state_anchor_object : public abstract_object<state_anchor_object, implementation_ids, impl_anchor_object_type>
   {
      public:
         // The anchor record itself (§4.3)
         protocol::anchor_record_v1   anchor_record;

         // Set of witness account IDs that have attested to this anchor
         flat_set<account_id_type>    attesting_witnesses;

         // Snapshot of the active witness schedule at anchor_height,
         // used for the 2/3 attestation threshold check (§5.1).
         flat_set<witness_id_type>    active_witnesses;

         // Whether the anchor has reached 2/3 attestation threshold
         bool                         is_final = false;

         // Whether the anchor has been pinned (challenge window elapsed
         // with no valid dispute). Pinned anchors may be used for pruning.
         bool                         is_pinned = false;

         // Height at which the challenge window closes. Anchors are
         // provisional until this height; a valid dispute before this
         // height voids the anchor (§5.2).
         uint32_t                     challenge_window_end = 0;

         // Height at which the anchor was created (maintenance boundary)
         uint32_t                     creation_height = 0;
   };

   struct by_anchor_height;

   using anchor_multi_index_type = multi_index_container<
      state_anchor_object,
      indexed_by<
         ordered_unique< tag<by_id>,
            member<object, object_id_type, &object::id>
         >,
         ordered_unique< tag<by_anchor_height>,
            member<state_anchor_object, uint32_t, &state_anchor_object::creation_height>
         >
      >
   >;
   using anchor_index = generic_index<state_anchor_object, anchor_multi_index_type>;

} } // graphene::chain

MAP_OBJECT_ID_TO_TYPE(graphene::chain::state_anchor_object)

FC_REFLECT( graphene::chain::state_anchor_object,
            (anchor_record)(attesting_witnesses)(active_witnesses)(is_final)(is_pinned)(challenge_window_end)(creation_height) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::chain::state_anchor_object )
