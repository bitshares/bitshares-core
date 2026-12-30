/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Anchor evaluator implementations (§5 of BSIP).
 */

#include <graphene/chain/anchor_evaluator.hpp>
#include <graphene/chain/anchor_object.hpp>
#include <graphene/chain/cse_encoding.hpp>
#include <graphene/chain/cse_field_table.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/witness_schedule_object.hpp>

#include <fc/crypto/sha256.hpp>
#include <fc/crypto/elliptic.hpp>

namespace graphene { namespace chain {

void_result attest_anchor_evaluator::do_evaluate(
    const protocol::attest_anchor_operation& op )
{
   // Phase 1 hardfork gating
   FC_ASSERT( db().head_block_time() >= HARDFORK_ANCHOR_TIME,
              "Anchor attestations require the Phase 1 hardfork" );

   // The anchor must exist
   _anchor = &db().get< state_anchor_object >( op.anchor_id );
   FC_ASSERT( _anchor->id.space() == 2 && _anchor->id.type() == impl_anchor_object_type,
              "anchor_id must reference a state_anchor_object" );

   // op.witness is the witness's account (1.2.x); resolve it to the
   // witness object (1.6.x) that the schedule holds.
   const auto& widx = db().get_index_type< witness_index >().indices().get< by_account >();
   auto wit_itr = widx.find( op.witness );
   FC_ASSERT( wit_itr != widx.end(), "No witness object for account ${a}", ("a", op.witness) );
   const witness_object& witness_obj = *wit_itr;

   // Get the active witness schedule at the anchor's height
   // (the current schedule is used; it is the schedule at anchor_height
   // only while no new maintenance has shuffled it since)
   _schedule = &db().get_witness_schedule_object();

   // Witness must be in the active schedule
   bool found = false;
   for ( const auto& w : _schedule->current_shuffled_witnesses )
   {
      if ( w == witness_obj.id ) { found = true; break; }
   }
   FC_ASSERT( found, "Witness is not in the active schedule" );

   // Witness must not have already attested (compare by witness account id)
   FC_ASSERT( _anchor->attesting_witnesses.find( op.witness ) ==
                  _anchor->attesting_witnesses.end(),
              "Witness has already attested to this anchor" );
   // Verify the witness signature over H(anchor_record_v1) (§5.1).
   // The signature binds the witness to this specific anchor record.
   // Recover the public key from the signature and check it against the
   // witness's active authority keys on their account object.
   fc::sha256 anchor_digest = anchor_record_hash(_anchor->anchor_record);
   fc::ecc::public_key recovered_pubkey(op.signature, anchor_digest, false);
   bool sig_valid = false;
   if ( recovered_pubkey != fc::ecc::public_key() )
   {
      const account_object& acct = witness_obj.witness_account(db());
      for ( const auto& kak : acct.active.key_auths )
      {
         if ( kak.first == recovered_pubkey )
         {
            sig_valid = true;
            break;
         }
      }
   }
   FC_ASSERT( sig_valid, "Invalid attestation signature" );

   return void_result{};
}

object_id_type attest_anchor_evaluator::do_apply(
    const protocol::attest_anchor_operation& op )
{
   // Add the witness to the attesting set
   db().modify( *_anchor, [&]( state_anchor_object& a ) {
      a.attesting_witnesses.insert( op.witness );
   });

   // Check if 2/3 of the active schedule has attested (§5.1)
   uint32_t total_witnesses = (uint32_t)_schedule->current_shuffled_witnesses.size();
   uint32_t attesting = (uint32_t)_anchor->attesting_witnesses.size();

   // 2/3 threshold: attesting * 3 >= total * 2
   if ( attesting * 3 >= total_witnesses * 2 && !_anchor->is_final )
   {
      db().modify( *_anchor, [&]( state_anchor_object& a ) {
         a.is_final = true;
         a.anchor_record.attestation_height = db().head_block_num();
      });
   }

   return op.anchor_id;
}

void_result dispute_anchor_evaluator::do_evaluate(
    const protocol::dispute_anchor_operation& op )
{
   // Phase 1 hardfork gating
   FC_ASSERT( db().head_block_time() >= HARDFORK_ANCHOR_TIME,
              "Anchor disputes require the Phase 1 hardfork" );

   // The anchor must exist
   _anchor = &db().get< state_anchor_object >( op.anchor_id );
   FC_ASSERT( _anchor->id.space() == 2 && _anchor->id.type() == impl_anchor_object_type,
              "anchor_id must reference a state_anchor_object" );


   // The disputed object must exist
   const object& disputed_obj = db().get_object( op.object_id );

   // Objective verification (§5.2): re-encode the disputed object from the
   // database using its registered CSE-1 encoder and compare against the
   // claimed canonical_bytes. Without object encoders, we can only check the
   // digest self-consistency below.
   bool canonical_matches = false;
   const auto* encoder = graphene::chain::cse::cse_object_codec::instance().find_encoder(
      op.object_id.space(), op.object_id.type() );
   if ( encoder ) {
      graphene::chain::cse::cse_encoder enc;
      (*encoder)(disputed_obj, enc);
      canonical_matches = ( enc.buffer() == op.canonical_bytes );
   } else {
      // No encoder registered yet; fall back to digest self-consistency only.
      canonical_matches = true;
   }
   FC_ASSERT( canonical_matches,
              "canonical_bytes does not match the CSE-1 encoding of ${id}",
              ("id", op.object_id) );

   // The claimed digest contribution must be the CSE-1 leaf of the claimed
   // canonical bytes. This binds the claim to the evidence.
   fc::sha256 claimed = cse::compute_leaf( op.object_id.space(),
                                           op.object_id.type(),
                                           op.object_id.instance(),
                                           op.canonical_bytes );
   FC_ASSERT( claimed == op.claimed_digest_contribution,
              "claimed_digest_contribution does not match canonical_bytes" );

    // A dispute against a finalized (pinned) anchor is a hard stop (§5.2).
    // It must be rejected here, in do_evaluate, never thrown from do_apply:
    // an exception during do_apply aborts block application on every node.
    // Also enforce the challenge window: disputes after challenge_window_end
    // (when the anchor becomes pinned) are hard stops.
    if ( _anchor->is_pinned || db().head_block_num() > _anchor->challenge_window_end ) {
       FC_ASSERT( false,
                  "Dispute against a pinned anchor: refusing to continue (§5.2)" );
    }

    return void_result{};
}

object_id_type dispute_anchor_evaluator::do_apply(
    const protocol::dispute_anchor_operation& op )
{
   // Before pinning: void the anchor by clearing attestations (§5.2).
   // The finalized case is rejected in do_evaluate.
   db().modify( *_anchor, [&]( state_anchor_object& a ) {
      a.attesting_witnesses.clear();
      a.is_final = false;
   });

   return op.anchor_id;
}

} } // graphene::chain

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::chain::state_anchor_object )
