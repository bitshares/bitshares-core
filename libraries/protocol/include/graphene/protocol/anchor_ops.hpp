/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Anchor operations for Prunable Witness Nodes (§5 of BSIP).
 *
 * attest_anchor_operation: a witness signs H(anchor_record_v1). Attestations
 * gossip and aggregate into a state_anchor_object once at least 2/3 of the
 * active schedule at anchor_height has signed (§5.1).
 *
 * dispute_anchor_operation: any node may publish a dispute carrying
 * (anchor_id, object_id, canonical_bytes, claimed_digest_contribution).
 * Because the encoding is public and pinned, a dispute is objectively
 * checkable by any third party without replaying the chain (§5.1).
 */

#pragma once

#include <graphene/protocol/base.hpp>
#include <graphene/protocol/anchor.hpp>
#include <graphene/protocol/operations.hpp>

#include <fc/reflect/reflect.hpp>

namespace graphene { namespace protocol {

/// A witness attests to an anchor record by signing its hash (§5.1).
struct attest_anchor_operation : public base_operation {
   struct fee_params_t { uint64_t fee = 100 * GRAPHENE_BLOCKCHAIN_PRECISION; };

   asset           fee;         ///< Operation fee
   extensions_type extensions;  // reserved for future use

   object_id_type  anchor_id;      // which anchor is being attested (2.19.x)
   account_id_type witness;        // the attesting witness
   signature_type  signature;      // signature over H(anchor_record_v1)

   account_id_type fee_payer()const { return witness; }
   void validate()const;

   void get_required_owner_authorities( flat_set<account_id_type>& a )const {
      a.insert(witness);
   }
   void get_required_active_authorities( flat_set<account_id_type>& a )const {
      a.insert(witness);
   }
   void get_required_owner_authorities( vector<authority>& a )const { (void)a; }
   void get_required_active_authorities( vector<authority>& a )const { (void)a; }
};

/// A dispute against an anchor, objectively checkable without replay (§5.1).
struct dispute_anchor_operation : public base_operation {
   struct fee_params_t { uint64_t fee = 1000 * GRAPHENE_BLOCKCHAIN_PRECISION; };

   asset           fee;         ///< Operation fee
   extensions_type extensions;  // reserved for future use

   object_id_type   anchor_id;        // disputed anchor (2.19.x)
   object_id_type   object_id;        // disputed object
   vector<char>     canonical_bytes;  // claimed canonical encoding of object
   fc::sha256       claimed_digest_contribution; // claimed leaf hash contribution
   account_id_type  disputing_account; // who filed the dispute

   account_id_type fee_payer()const { return disputing_account; }
   void validate()const;

   void get_required_owner_authorities( flat_set<account_id_type>& a )const {
      a.insert(disputing_account);
   }
   void get_required_active_authorities( flat_set<account_id_type>& a )const {
      a.insert(disputing_account);
   }
   void get_required_owner_authorities( vector<authority>& a )const { (void)a; }
   void get_required_active_authorities( vector<authority>& a )const { (void)a; }
};

} } // graphene::protocol

FC_REFLECT( graphene::protocol::attest_anchor_operation,
            (fee)(extensions)(anchor_id)(witness)(signature) )

FC_REFLECT( graphene::protocol::dispute_anchor_operation,
            (fee)(extensions)(anchor_id)(object_id)(canonical_bytes)
            (claimed_digest_contribution)(disputing_account) )

FC_REFLECT( graphene::protocol::attest_anchor_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::dispute_anchor_operation::fee_params_t, (fee) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::attest_anchor_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_anchor_operation )
