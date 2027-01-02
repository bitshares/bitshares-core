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

#include <graphene/chain/database.hpp>
#include <graphene/chain/db_with.hpp>
#include <graphene/chain/hardfork.hpp>

#include <graphene/chain/block_summary_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/operation_history_object.hpp>

#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/samet_fund_object.hpp>
#include <graphene/chain/transaction_history_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/evaluator.hpp>
#include <graphene/chain/witness_schedule_object.hpp>
#include <graphene/chain/anchor_object.hpp>

#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/anchor.hpp>

#include <fc/io/raw.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/thread/parallel.hpp>
#include <algorithm>
namespace graphene { namespace chain {

bool database::is_known_block( const block_id_type& id )const
{
   return _fork_db.is_known_block(id) || _block_id_to_block.contains(id);
}
/**
 * Only return true *if* the transaction has not expired or been invalidated. If this
 * method is called with a VERY old transaction we will return false, they should
 * query things by blocks if they are that old.
 */
bool database::is_known_transaction( const transaction_id_type& id )const
{
   const auto& trx_idx = get_index_type<transaction_index>().indices().get<by_trx_id>();
   return trx_idx.find( id ) != trx_idx.end();
}

block_id_type  database::get_block_id_for_num( uint32_t block_num )const
{ try {
   return _block_id_to_block.fetch_block_id( block_num );
} FC_CAPTURE_AND_RETHROW( (block_num) ) } // GCOVR_EXCL_LINE

optional<signed_block> database::fetch_block_by_id( const block_id_type& id )const
{
   auto b = _fork_db.fetch_block( id );
   if( b )
      return b->data;
   // Stored blocks are packed in the format of their own height. Unpack under
   // the same format or gated fields vanish and the id no longer matches.
   fc::raw::scoped_pq_format fmt(
      serialization_format_for_block( block_header::num_from_id( id ) ) );
   return _block_id_to_block.fetch_optional(id);
}

optional<signed_block> database::fetch_block_by_number( uint32_t num )const
{
   auto results = _fork_db.fetch_block_by_number(num);
   if( results.size() == 1 )
      return results[0]->data;
   fc::raw::scoped_pq_format fmt( serialization_format_for_block( num ) );
   return _block_id_to_block.fetch_by_number(num);
}

fc::raw::pq_format database::serialization_format_for_block( uint32_t block_num )const
{
   // GOV-4: The wire format for a block is keyed only by the immutable,
   // chain-recorded activation height (stamped once in db_maint.cpp when the
   // one-way pq_serialization_active latch is promoted). Never estimate the
   // activation block from head_block_time: that produced a moving boundary
   // that misclassified blocks after the hardfork time, breaking serving,
   // fork-switches and restarts. Never trust the committee-settable
   // pq_activation_block_num either (rejected at the committee evaluator).
   const uint32_t activation_height = get_global_properties().pq_activation_height;
   if( activation_height == 0 )
      return fc::raw::pq_format::legacy;
   return block_num >= activation_height ? fc::raw::pq_format::current : fc::raw::pq_format::legacy;
}

optional<signed_block> database::fetch_block_for_serving( const block_id_type& id )const
{
   auto blk = fetch_block_by_id( id );
   if( !blk )
      return blk;
   return blk;
}

bool database::is_pq_serialization_active()const
{
   // BTS-PQ-1: Two-phase activation.
   // PQ serialization is active when: the governance latch (pq_serialization_active)
   // is set, or emergency sunset (pq_emergency_sunset) is active.
   // The compile-time HARDFORK_BTS_PQ_1_TIME value is a release floor and
   // devnet override — it is NOT an automatic activation path. Per F1, activation
   // requires an on-chain vote; the time floor never autoactivates serialization.
   if( get_global_properties().parameters.get_pq_emergency_sunset() )
      return true;
   if( get_global_properties().parameters.get_pq_serialization_active() )
      return true;
   return false;
}

bool database::is_stealth_active()const
{
   // S1: Stealth activation requires ALL of:
   //  (1) compile-time release floor HARDFORK_STEALTH_TIME passed;
   //  (2) one-way committee latch stealth_active set;
   //  (3) prerequisite: PQ serialization active.
   if( !HARDFORK_STEALTH_PASSED(head_block_time()) )
      return false;
   if( !get_global_properties().parameters.get_pq_serialization_active() )
      return false;
   if( !get_global_properties().parameters.get_stealth_active() )
      return false;
   return true;
}

fc::raw::scoped_pq_format database::format_scope_for_block( uint32_t block_num )const
{
   // GOV-13: pack/unpack the item in the same wire format it was produced in,
   // keyed by the immutable recorded activation height (never the moving
   // time-floor estimate). Peers/RPCs recompute the id from served bytes, so
   // format mismatch makes the item unlinkable.
   return fc::raw::scoped_pq_format( serialization_format_for_block( block_num ) );
}

namespace {

// Emit the BSIP-145 state anchor for the block being produced (PLAN I2).
// The anchor commits to the pre-block state, which is the exact state
// validate_block_header() recomputes on every validator when the block is
// pushed. The ten-minute acceptance delay after PQ activation applies to both
// the classical and the PQ block-signing paths. The global property that
// records the emitted anchor is written from the applied block in
// _apply_block(), inside the block's undo session, so producer and validator
// always hash the same state.
void set_pending_state_anchor( database& db, signed_block& pending_block )
{
   if( !db.is_pq_serialization_active() )
      return;
   const uint32_t activation_time = db.get_global_properties().pq_activation_time;
   // Spec §10.2: wait at least ten minutes after activation before emitting
   // the first state anchor. Activation time 0 means not stamped (devnet),
   // where the anchor is emitted immediately as before.
   if( activation_time != 0 &&
       db.head_block_time().sec_since_epoch() < activation_time + 600 )
      return;
   pending_block.state_anchor.value = db.compute_state_hash();
}

} // namespace

optional<vector<char>> database::fetch_raw_block( uint32_t num )const
{
   return _block_id_to_block.fetch_raw_block( num );
}

optional<raw_block_info> database::raw_block_pos_and_size( uint32_t num )const
{
   return _block_id_to_block.raw_block_pos_and_size( num );
}

const signed_transaction& database::get_recent_transaction(const transaction_id_type& trx_id) const
{
   auto& index = get_index_type<transaction_index>().indices().get<by_trx_id>();
   auto itr = index.find(trx_id);
   FC_ASSERT(itr != index.end());
   return itr->trx;
}

std::vector<block_id_type> database::get_block_ids_on_fork(block_id_type head_of_fork) const
{
  pair<fork_database::branch_type, fork_database::branch_type> branches
        = _fork_db.fetch_branch_from(head_block_id(), head_of_fork);
  if( !((branches.first.back()->previous_id() == branches.second.back()->previous_id())) )
  {
     edump( (head_of_fork)
            (head_block_id())
            (branches.first.size())
            (branches.second.size()) );
     assert(branches.first.back()->previous_id() == branches.second.back()->previous_id());
  }
  std::vector<block_id_type> result;
  for (const item_ptr& fork_block : branches.second)
    result.emplace_back(fork_block->id);
  result.emplace_back(branches.first.back()->previous_id());
  return result;
}

/**
 * Push block "may fail" in which case every partial change is unwound.  After
 * push block is successful the block is appended to the chain database on disk.
 *
 * @return true if we switched forks as a result of this push.
 */
bool database::push_block(const signed_block& new_block, uint32_t skip)
{
//   idump((new_block.block_num())(new_block.id())(new_block.timestamp)(new_block.previous));
   bool result;
   detail::with_skip_flags( *this, skip, [&]()
   {
      detail::without_pending_transactions( *this, std::move(_pending_tx),
      [&]()
      {
         result = _push_block(new_block);
      });
   });
   return result;
}

bool database::_push_block(const signed_block& new_block)
{ try {
   uint32_t skip = get_node_properties().skip_flags;

   const auto now = fc::time_point::now().sec_since_epoch();
   if( _fork_db.head() && new_block.timestamp.sec_since_epoch() > now - 86400 )
   {
      // verify that the block signer is in the current set of active witnesses.
      shared_ptr<fork_item> prev_block = _fork_db.fetch_block( new_block.previous );
      GRAPHENE_ASSERT( prev_block, unlinkable_block_exception, "block does not link to known chain" );
      if( prev_block->scheduled_witnesses && 0 == (skip&(skip_witness_schedule_check|skip_witness_signature)) )
         verify_signing_witness( new_block, *prev_block );
   }

   const shared_ptr<fork_item> new_head = _fork_db.push_block(new_block);
   //If the head block from the longest chain does not build off of the current head, we need to switch forks.
   if( new_head->data.previous != head_block_id() )
   {
      //If the newly pushed block is the same height as head, we get head back in new_head
      //Only switch forks if new_head is actually higher than head
      if( new_head->data.block_num() > head_block_num() )
      {
         wlog( "Switching to fork: ${id}", ("id",new_head->data.id()) );
         auto branches = _fork_db.fetch_branch_from(new_head->data.id(), head_block_id());

         // pop blocks until we hit the forked block
         while( head_block_id() != branches.second.back()->data.previous )
         {
            ilog( "popping block #${n} ${id}", ("n",head_block_num())("id",head_block_id()) );
            pop_block();
         }

         // push all blocks on the new fork
         for( auto ritr = branches.first.rbegin(); ritr != branches.first.rend(); ++ritr )
         {
               ilog( "pushing block from fork #${n} ${id}", ("n",(*ritr)->data.block_num())("id",(*ritr)->id) );
               optional<fc::exception> except;
               try {
                  undo_database::session session = _undo_db.start_undo_session();
                  fc::raw::scoped_pq_format fmt(
                     serialization_format_for_block( (*ritr)->data.block_num() ) );
                  apply_block( (*ritr)->data, skip );
                  update_witnesses( **ritr );
                  _block_id_to_block.store( (*ritr)->data.id(), (*ritr)->data );
                  session.commit();
               }
               catch ( const fc::exception& e ) { except = e; }
               if( except )
               {
                  wlog( "exception thrown while switching forks ${e}", ("e",except->to_detail_string() ) );
                  // remove the rest of branches.first from the fork_db, those blocks are invalid
                  while( ritr != branches.first.rend() )
                  {
                     ilog( "removing block from fork_db #${n} ${id}",
                           ("n",(*ritr)->data.block_num())("id",(*ritr)->id) );
                     _fork_db.remove( (*ritr)->id );
                     ++ritr;
                  }
                  _fork_db.set_head( branches.second.front() );

                  // pop all blocks from the bad fork
                  while( head_block_id() != branches.second.back()->data.previous )
                  {
                     ilog( "popping block #${n} ${id}", ("n",head_block_num())("id",head_block_id()) );
                     pop_block();
                  }

                  ilog( "Switching back to fork: ${id}", ("id",branches.second.front()->data.id()) );
                  // restore all blocks from the good fork
                  for( auto ritr2 = branches.second.rbegin(); ritr2 != branches.second.rend(); ++ritr2 )
                  {
                     ilog( "pushing block #${n} ${id}", ("n",(*ritr2)->data.block_num())("id",(*ritr2)->id) );
                     auto session = _undo_db.start_undo_session();
                     fc::raw::scoped_pq_format fmt(
                        serialization_format_for_block( (*ritr2)->data.block_num() ) );
                     apply_block( (*ritr2)->data, skip );
                     _block_id_to_block.store( (*ritr2)->data.id(), (*ritr2)->data );
                     session.commit();
                  }
                  throw *except;
               }
         }
         return true;
      }
      else return false;
   }

   try {
      auto session = _undo_db.start_undo_session();
      fc::raw::scoped_pq_format fmt( serialization_format_for_block( new_block.block_num() ) );
      apply_block(new_block, skip);
      if( new_block.timestamp.sec_since_epoch() > now - 86400 )
         update_witnesses( *new_head );
      _block_id_to_block.store(new_block.id(), new_block);
      session.commit();
   } catch ( const fc::exception& e ) {
      elog("Failed to push new block:\n${e}", ("e", e.to_detail_string()));
      _fork_db.remove( new_block.id() );
      throw;
   }

   return false;
} FC_CAPTURE_AND_RETHROW( (new_block) ) } // GCOVR_EXCL_LINE

void database::verify_signing_witness( const signed_block& new_block, const fork_item& fork_entry )const
{
   FC_ASSERT( new_block.timestamp >= fork_entry.next_block_time );
   uint32_t slot_num = ( new_block.timestamp - fork_entry.next_block_time ).to_seconds() / block_interval();
   uint64_t index = ( fork_entry.next_block_aslot + slot_num ) % fork_entry.scheduled_witnesses->size();
   const auto& scheduled_witness = (*fork_entry.scheduled_witnesses)[index];
   FC_ASSERT( new_block.witness == scheduled_witness.first, "Witness produced block at wrong time",
              ("block witness",new_block.witness)("scheduled",scheduled_witness)("slot_num",slot_num) );
   FC_ASSERT( new_block.validate_signee( static_cast<fc::ecc::public_key>(scheduled_witness.second) ) );
}

void database::update_witnesses( fork_item& fork_entry )const
{
   if( fork_entry.scheduled_witnesses ) return;

   const dynamic_global_property_object& dpo = get_dynamic_global_properties();
   fork_entry.next_block_aslot = dpo.current_aslot + 1;
   fork_entry.next_block_time = get_slot_time( 1 );

   const witness_schedule_object& wso = get_witness_schedule_object();
   fork_entry.scheduled_witnesses = std::make_shared< vector< pair< witness_id_type, public_key_type > > >();
   fork_entry.scheduled_witnesses->reserve( wso.current_shuffled_witnesses.size() );
   for( size_t i = 0; i < wso.current_shuffled_witnesses.size(); ++i )
   {
       const auto& witness = wso.current_shuffled_witnesses[i](*this);
       fork_entry.scheduled_witnesses->emplace_back( wso.current_shuffled_witnesses[i], witness.signing_key );
   }
}

/**
 * Attempts to push the transaction into the pending queue
 *
 * When called to push a locally generated transaction, set the skip_block_size_check bit on the skip argument. This
 * will allow the transaction to be pushed even if it causes the pending block size to exceed the maximum block size.
 * Although the transaction will probably not propagate further now, as the peers are likely to have their pending
 * queues full as well, it will be kept in the queue to be propagated later when a new block flushes out the pending
 * queues.
 */
processed_transaction database::push_transaction( const precomputable_transaction& trx, uint32_t skip )
{ try {
   // see https://github.com/bitshares/bitshares-core/issues/1573
   FC_ASSERT( fc::raw::pack_size( trx ) < (1024 * 1024), "Transaction exceeds maximum transaction size." );
   processed_transaction result;
   detail::with_skip_flags( *this, skip, [&]()
   {
      result = _push_transaction( trx );
   } );
   return result;
} FC_CAPTURE_AND_RETHROW( (trx) ) } // GCOVR_EXCL_LINE

processed_transaction database::_push_transaction( const precomputable_transaction& trx )
{
   // If this is the first transaction pushed after applying a block, start a new undo session.
   // This allows us to quickly rewind to the clean state of the head block, in case a new block arrives.
   if( !_pending_tx_session.valid() )
      _pending_tx_session = _undo_db.start_undo_session();

   // Create a temporary undo session as a child of _pending_tx_session.
   // The temporary session will be discarded by the destructor if
   // _apply_transaction fails.  If we make it to merge(), we
   // apply the changes.

   auto temp_session = _undo_db.start_undo_session();
   auto processed_trx = _apply_transaction( trx );
   _pending_tx.push_back(processed_trx);

   // notify_changed_objects();
   // The transaction applied successfully. Merge its changes into the pending block session.
   temp_session.merge();

   // notify anyone listening to pending transactions
   notify_on_pending_transaction( trx );
   return processed_trx;
}

processed_transaction database::validate_transaction( const signed_transaction& trx )
{
   auto session = _undo_db.start_undo_session();
   return _apply_transaction( trx );
}

class undo_session_nesting_guard {
public:
   undo_session_nesting_guard( uint32_t& nesting_counter, const database& db )
      : orig_value(nesting_counter), counter(nesting_counter)
   {
      FC_ASSERT( counter < db.get_global_properties().active_witnesses.size() * 2,
                 "Max undo session nesting depth exceeded!" );
      ++counter;
   }
   ~undo_session_nesting_guard()
   {
      --counter;
      // GCOVR_EXCL_START
      // Defensive code, should not happen
      if( counter != orig_value )
         elog( "Unexpected undo session nesting count value: ${n} != ${o}", ("n",counter)("o",orig_value) );
      // GCOVR_EXCL_STOP
   }
private:
    const uint32_t  orig_value;
    uint32_t& counter;
};

processed_transaction database::push_proposal(const proposal_object& proposal)
{ try {
   transaction_evaluation_state eval_state(this);
   eval_state._is_proposed_trx = true;

   eval_state.operation_results.reserve(proposal.proposed_transaction.operations.size());
   processed_transaction ptrx(proposal.proposed_transaction);
   eval_state._trx = &ptrx;
   size_t old_applied_ops_size = _applied_ops.size();
   auto old_vop = _current_virtual_op;

   try {
      undo_session_nesting_guard guard( _undo_session_nesting_depth, *this );
      if( _undo_db.size() >= _undo_db.max_size() )
         _undo_db.set_max_size( _undo_db.size() + 1 );
      auto session = _undo_db.start_undo_session(true);
      for( auto& op : proposal.proposed_transaction.operations )
         eval_state.operation_results.emplace_back(apply_operation(eval_state, op)); // This is a virtual operation
      // Make sure there is no unpaid samet fund debt
      const auto& samet_fund_idx = get_index_type<samet_fund_index>().indices().get<by_unpaid>();
      FC_ASSERT( samet_fund_idx.empty() || samet_fund_idx.begin()->unpaid_amount == 0,
                 "Unpaid SameT Fund debt detected" );
      remove(proposal);
      session.merge();
   } catch ( const fc::exception& e ) {
      if( head_block_time() <= HARDFORK_483_TIME )
      {
         for( size_t i=old_applied_ops_size,n=_applied_ops.size(); i<n; i++ )
         {
            ilog( "removing failed operation from applied_ops: ${op}", ("op", *(_applied_ops[i])) );
            _applied_ops[i].reset();
         }
      }
      else
      {
         _current_virtual_op = old_vop;
         _applied_ops.resize( old_applied_ops_size );
      }
      wlog( "${e}", ("e",e.to_detail_string() ) );
      throw;
   }

   ptrx.operation_results = std::move(eval_state.operation_results);
   return ptrx;
} FC_CAPTURE_AND_RETHROW( (proposal) ) } // GCOVR_EXCL_LINE

signed_block database::generate_block(
   fc::time_point_sec when,
   witness_id_type witness_id,
   const fc::ecc::private_key& block_signing_private_key,
   uint32_t skip /* = 0 */
   )
{ try {
   signed_block result;
   detail::with_skip_flags( *this, skip, [&]()
   {
      result = _generate_block( when, witness_id, block_signing_private_key );
   } );
   return result;
} FC_CAPTURE_AND_RETHROW() } // GCOVR_EXCL_LINE

// Overload for PQ block signing (classical + PQ signatures)
signed_block database::generate_block(
   fc::time_point_sec when,
   witness_id_type witness_id,
   const fc::ecc::private_key& block_signing_private_key,
   const fc::mldsa87_private_key& block_signing_pq_private_key,
   uint32_t skip /* = 0 */
   )
{ try {
   signed_block result;
   detail::with_skip_flags( *this, skip, [&]()
   {
      result = _generate_block( when, witness_id, block_signing_private_key, block_signing_pq_private_key );
   } );
   return result;
} FC_CAPTURE_AND_RETHROW() } // GCOVR_EXCL_LINE

signed_block database::_generate_block(
   fc::time_point_sec when,
   witness_id_type witness_id,
   const fc::ecc::private_key& block_signing_private_key
   )
{
   try {
      // R3-CP-01: Dual verification enforcement for block production.
      // When FC_PQ_REQUIRE_DUAL_VERIFIER is set, the second backend must be
      // available; refuse block production (fail closed) otherwise. Production
      // deployments default FC_PQ_REQUIRE_DUAL_VERIFIER=ON and must install
      // the second backend (liboqs or AWS-LC).
#if defined(FC_PQ_REQUIRE_DUAL_VERIFIER)
      FC_ASSERT( fc::dual_verification_available(),
                 "Dual verification is required for block production but the "
                 "second backend is unavailable; refusing to produce blocks. "
                 "Install the second backend (liboqs or AWS-LC)." );
#endif

      fc::raw::scoped_pq_format fmt( serialization_format_for_block( head_block_num() + 1 ) );
   uint32_t skip = get_node_properties().skip_flags;
   uint32_t slot_num = get_slot_at_time( when );
   FC_ASSERT( slot_num > 0 );
   witness_id_type scheduled_witness = get_scheduled_witness( slot_num );
   FC_ASSERT( scheduled_witness == witness_id );

   //
   // The following code throws away existing pending_tx_session and
   // rebuilds it by re-applying pending transactions.
   //
   // This rebuild is necessary because pending transactions' validity
   // and semantics may have changed since they were received, because
   // time-based semantics are evaluated based on the current block
   // time.  These changes can only be reflected in the database when
   // the value of the "when" variable is known, which means we need to
   // re-apply pending transactions in this method.
   //

   // pop pending state (reset to head block state)
   _pending_tx_session.reset();

   // Check witness signing key
   if( 0 == (skip & skip_witness_signature) )
   {
      // Note: if this check failed (which won't happen in normal situations),
      // we would have temporarily broken the invariant that
      // _pending_tx_session is the result of applying _pending_tx.
      // In this case, when the node received a new block,
      // the push_block() call will re-create the _pending_tx_session.
      FC_ASSERT( static_cast<fc::ecc::public_key>(witness_id(*this).signing_key) == block_signing_private_key.get_public_key() );
   }

   // GOV-9: When PQ serialization is active, witnesses without a registered
   // PQ signing key cannot produce blocks (classical overload).
   if( is_pq_serialization_active() && !witness_id(*this).pq_signing_key.valid() )
   {
      FC_ASSERT( false, "Witness ${w} has no PQ signing key registered; "
                        "PQ serialization is active. Register a PQ key "
                        "before producing blocks.",
                 ("w", witness_id) );
   }

   static const size_t max_partial_block_header_size = ( fc::raw::pack_size( signed_block_header() )
                                                       - fc::raw::pack_size( witness_id_type() ) ) // witness_id
                                                       + 3; // max space to store size of transactions
                                                            // (out of block header),
                                                            // +3 means 3*7=21 bits so it's practically safe
   const size_t max_block_header_size = max_partial_block_header_size + fc::raw::pack_size( witness_id );
   auto maximum_block_size = get_global_properties().parameters.maximum_block_size;
   size_t total_block_size = max_block_header_size;

   signed_block pending_block;

   _pending_tx_session = _undo_db.start_undo_session();

   uint64_t postponed_tx_count = 0;
   for( const processed_transaction& tx : _pending_tx )
   {
      size_t new_total_size = total_block_size + fc::raw::pack_size( tx );

      // postpone transaction if it would make block too big
      if( new_total_size > maximum_block_size )
      {
         postponed_tx_count++;
         continue;
      }

      try
      {
         auto temp_session = _undo_db.start_undo_session();
         processed_transaction ptx = _apply_transaction( tx );
         // Clear results to save disk space and network bandwidth.
         // This may break client applications which rely on the results.
         ptx.operation_results.clear();

         // We have to recompute pack_size(ptx) because it may be different
         // than pack_size(tx) (i.e. if one or more results increased
         // their size)
         new_total_size = total_block_size + fc::raw::pack_size( ptx );
         // postpone transaction if it would make block too big
         if( new_total_size > maximum_block_size )
         {
            postponed_tx_count++;
            continue;
         }

         temp_session.merge();

         total_block_size = new_total_size;
         pending_block.transactions.push_back( ptx );
      }
      catch ( const fc::exception& e )
      {
         // Do nothing, transaction will not be re-applied
         wlog( "Transaction was not processed while generating block due to ${e}", ("e", e) );
         wlog( "The transaction was ${t}", ("t", tx) );
      }
   }
   if( postponed_tx_count > 0 )
   {
      wlog( "Postponed ${n} transactions due to block size limit", ("n", postponed_tx_count) );
   }

   _pending_tx_session.reset();

   // We have temporarily broken the invariant that
   // _pending_tx_session is the result of applying _pending_tx, as
   // _pending_tx now consists of the set of postponed transactions.
   // However, the push_block() call below will re-create the
   // _pending_tx_session.

   pending_block.previous = head_block_id();
   pending_block.timestamp = when;
   pending_block.transaction_merkle_root = pending_block.calculate_merkle_root();
   pending_block.witness = witness_id;

   // Phase 1: emit anchor_record_v1 in block_header.extensions at maintenance
   // boundary (§4.3, issue 1136 review).
   if ( HARDFORK_ANCHOR_PASSED( when ) &&
        get_dynamic_global_properties().next_maintenance_time <= when )
   {
      protocol::extensions_type exts;
      protocol::anchor_record_v1 record = make_anchor_record(*this);
      exts.insert( record );
      pending_block.extensions = exts;
   }

   if( 0 == (skip & skip_witness_signature) )
      pending_block.sign( block_signing_private_key );

   // Set the state anchor for this block (BSIP-145 / Spec §10.2, PLAN I2).
   // The anchor commits to the pre-block state, so the validator recomputes
   // the same hash, and it is recorded in the global properties by
   // _apply_block() once the block is applied.
   set_pending_state_anchor( *this, pending_block );

   push_block( pending_block, skip | skip_transaction_signatures ); // skip authority check when pushing
                                                                    // self-generated blocks

   return pending_block;
} FC_CAPTURE_AND_RETHROW( (witness_id) ) } // GCOVR_EXCL_LINE

// Overload for PQ block signing (classical + PQ signatures)
signed_block database::_generate_block(
   fc::time_point_sec when,
   witness_id_type witness_id,
   const fc::ecc::private_key& block_signing_private_key,
   const fc::mldsa87_private_key& block_signing_pq_private_key
   )
{
   try {
      // R3-CP-01: Dual verification enforcement for block production.
      // When FC_PQ_REQUIRE_DUAL_VERIFIER is set, the second backend must be
      // available; refuse block production (fail closed) otherwise. Production
      // deployments default FC_PQ_REQUIRE_DUAL_VERIFIER=ON and must install
      // the second backend (liboqs or AWS-LC).
#if defined(FC_PQ_REQUIRE_DUAL_VERIFIER)
      FC_ASSERT( fc::dual_verification_available(),
                 "Dual verification is required for block production but the "
                 "second backend is unavailable; refusing to produce blocks. "
                 "Install the second backend (liboqs or AWS-LC)." );
#endif

      fc::raw::scoped_pq_format fmt( serialization_format_for_block( head_block_num() + 1 ) );
   uint32_t skip = get_node_properties().skip_flags;
   uint32_t slot_num = get_slot_at_time( when );
   FC_ASSERT( slot_num > 0 );
   witness_id_type scheduled_witness = get_scheduled_witness( slot_num );
   FC_ASSERT( scheduled_witness == witness_id );

   // Check witness classical signing key
   if( 0 == (skip & skip_witness_signature) )
   {
      FC_ASSERT( static_cast<fc::ecc::public_key>(witness_id(*this).signing_key) == block_signing_private_key.get_public_key() );
   }

   // Check witness PQ signing key
   const auto& witness_obj = witness_id(*this);
   if( witness_obj.pq_signing_key.valid() )
   {
      // Verify PQ signing key matches
      auto expected_pq_key = *witness_obj.pq_signing_key;
      fc::mldsa87_public_key actual_mldsa_key = block_signing_pq_private_key.public_key();
      // pq_public_key_type tag 0 = ML-DSA-87 (canonical table).
      graphene::protocol::pq_public_key_type actual_pq_key( 0, actual_mldsa_key.data() );
      FC_ASSERT( expected_pq_key == actual_pq_key, "PQ signing key does not match witness PQ signing key" );
   }

   // GOV-9: When PQ serialization is active, witnesses without a registered
   // PQ signing key cannot produce blocks.
   if( is_pq_serialization_active() && !witness_obj.pq_signing_key.valid() )
   {
      FC_ASSERT( false, "Witness ${w} has no PQ signing key registered; "
                        "PQ serialization is active. Register a PQ key "
                        "before producing blocks.",
                 ("w", witness_id) );
   }

   _pending_tx_session.reset();

   if( 0 == (skip & skip_witness_signature) )
   {
      FC_ASSERT( static_cast<fc::ecc::public_key>(witness_id(*this).signing_key) == block_signing_private_key.get_public_key() );
   }

   static const size_t max_partial_block_header_size = ( fc::raw::pack_size( signed_block_header() )
                                                        - fc::raw::pack_size( witness_id_type() ) ) // witness_id
                                                        + 3; // max space to store size of transactions
                                                         // (out of block header),
                                                         // +3 means 3*7=21 bits so it's practically safe
   const size_t max_block_header_size = max_partial_block_header_size + fc::raw::pack_size( witness_id );
   auto maximum_block_size = get_global_properties().parameters.maximum_block_size;
   size_t total_block_size = max_block_header_size;

   signed_block pending_block;

   _pending_tx_session = _undo_db.start_undo_session();

   uint64_t postponed_tx_count = 0;
   for( const processed_transaction& tx : _pending_tx )
   {
      size_t new_total_size = total_block_size + fc::raw::pack_size( tx );

      // postpone transaction if it would make block too big
      if( new_total_size > maximum_block_size )
      {
         postponed_tx_count++;
         continue;
      }

      try
      {
         auto temp_session = _undo_db.start_undo_session();
         processed_transaction ptx = _apply_transaction( tx );
         // Clear results to save disk space and network bandwidth.
         // This may break client applications which rely on the results.
         ptx.operation_results.clear();

         // We have to recompute pack_size(ptx) because it may be different
         // than pack_size(tx) (i.e. if one or more results increased
         // their size)
         new_total_size = total_block_size + fc::raw::pack_size( ptx );
         // postpone transaction if it would make block too big
         if( new_total_size > maximum_block_size )
         {
            postponed_tx_count++;
            continue;
         }

         temp_session.merge();

         total_block_size = new_total_size;
         pending_block.transactions.push_back( ptx );
      }
      catch ( const fc::exception& e )
      {
         // Do nothing, transaction will not be re-applied
         wlog( "Transaction was not processed while generating block due to ${e}", ("e", e) );
         wlog( "The transaction was ${t}", ("t", tx) );
      }
   }
   if( postponed_tx_count > 0 )
   {
      wlog( "Postponed ${n} transactions due to block size limit", ("n", postponed_tx_count) );
   }

   _pending_tx_session.reset();

   // We have temporarily broken the invariant that
   // _pending_tx_session is the result of applying _pending_tx, as
   // _pending_tx now consists of the set of postponed transactions.
   // However, the push_block() call below will re-create the
   // _pending_tx_session.
   pending_block.previous = head_block_id();
   pending_block.timestamp = when;
   pending_block.transaction_merkle_root = pending_block.calculate_merkle_root();
   pending_block.witness = witness_id;

   if( 0 == (skip & skip_witness_signature) )
      pending_block.sign( block_signing_private_key );

   // Also sign with PQ key
   if( 0 == (skip & skip_witness_signature) )
   {
       // Get the witness's PQ signing key
      const auto& witness_obj = witness_id(*this);
      if( witness_obj.pq_signing_key.valid() )
      {
         // Set the state anchor BEFORE PQ signing so the ML-DSA-87 signature
         // binds to the anchor value (Spec M.6). The same pre-block state,
         // delay, and recording rules apply as in the classical path.
         set_pending_state_anchor( *this, pending_block );

         // Sign the block with the witness ML-DSA-87 key. The signature binds the
         // block header, the classical witness signature, and the PQ key id.
         pending_block.sign_pq( block_signing_pq_private_key, get_chain_id(),
                                *witness_obj.pq_signing_key );
      }
   }

   push_block( pending_block, skip | skip_transaction_signatures );

   return pending_block;
} FC_CAPTURE_AND_RETHROW( (witness_id) ) } // GCOVR_EXCL_LINE

/**
 * Removes the most recent block from the database and
 * undoes any changes it made.
 */
void database::pop_block()
{ try {
   _pending_tx_session.reset();
   auto fork_db_head = _fork_db.head();
   FC_ASSERT( fork_db_head, "Trying to pop() from empty fork database!?" );
   if( fork_db_head->id == head_block_id() )
      _fork_db.pop_block();
   else
   {
      fork_db_head = _fork_db.fetch_block( head_block_id() );
      FC_ASSERT( fork_db_head, "Trying to pop() block that's not in fork database!?" );
   }
   pop_undo();
   _popped_tx.insert( _popped_tx.begin(),
                      fork_db_head->data.transactions.begin(),
                      fork_db_head->data.transactions.end() );
} FC_CAPTURE_AND_RETHROW() } // GCOVR_EXCL_LINE

void database::clear_pending()
{ try {
   assert( (_pending_tx.size() == 0) || _pending_tx_session.valid() );
   _pending_tx.clear();
   _pending_tx_session.reset();
} FC_CAPTURE_AND_RETHROW() } // GCOVR_EXCL_LINE

uint32_t database::push_applied_operation( const operation& op, bool is_virtual /* = true */ )
{
   _applied_ops.emplace_back( operation_history_object( op, _current_block_num, _current_trx_in_block,
                                    _current_op_in_trx, _current_virtual_op, is_virtual, _current_block_time ) );
   ++_current_virtual_op;
   return _applied_ops.size() - 1;
}
void database::set_applied_operation_result( uint32_t op_id, const operation_result& result )
{
   assert( op_id < _applied_ops.size() );
   if( _applied_ops[op_id] )
      _applied_ops[op_id]->result = result;
   else
   {
      elog( "Could not set operation result (head_block_num=${b})", ("b", head_block_num()) );
   }
}

const vector<optional< operation_history_object > >& database::get_applied_operations() const
{
   return _applied_ops;
}

//////////////////// private methods ////////////////////

void database::apply_block( const signed_block& next_block, uint32_t skip )
{
   auto block_num = next_block.block_num();
   if( !_checkpoints.empty() && _checkpoints.rbegin()->second != block_id_type() )
   {
      auto itr = _checkpoints.find( block_num );
      if( itr != _checkpoints.end() )
         FC_ASSERT( next_block.id() == itr->second, "Block did not match checkpoint", ("checkpoint",*itr)("block_id",next_block.id()) );

      if( _checkpoints.rbegin()->first >= block_num )
         skip = ~0;// WE CAN SKIP ALMOST EVERYTHING
   }

   detail::with_skip_flags( *this, skip, [&]()
   {
      _apply_block( next_block );
   } );
   return;
}

void database::_apply_block( const signed_block& next_block )
{ try {
   uint32_t next_block_num = next_block.block_num();
   uint32_t skip = get_node_properties().skip_flags;
   _applied_ops.clear();

   if( 0 == (skip & skip_block_size_check) )
   {
      FC_ASSERT( fc::raw::pack_size(next_block) <= get_global_properties().parameters.maximum_block_size );
   }

   FC_ASSERT( (skip & skip_merkle_check) || next_block.transaction_merkle_root == next_block.calculate_merkle_root(),
              "",
              ("next_block.transaction_merkle_root",next_block.transaction_merkle_root)
              ("calc",next_block.calculate_merkle_root())
              ("next_block",next_block)
              ("id",next_block.id()) );

   // GOV-21: reset per-block PQ signature byte counter at start of block.
   _pq_signature_bytes_in_block = 0;

   const witness_object& signing_witness = validate_block_header(skip, next_block);

   // PLAN I2: record the block's state anchor in chain state. This runs on
   // every node inside the block's undo session, so producer and validator
   // converge: the next block's pre-block hash includes exactly this value.
   if( is_pq_serialization_active() && next_block.state_anchor.value != fc::sha256() )
   {
      modify( get_global_properties(), [&next_block]( global_property_object& g ) {
         g.pq_state_anchor = next_block.state_anchor.value;
         g.pq_state_anchor_emitted = true;
      } );
   }
   const auto& dynamic_global_props = get_dynamic_global_properties();
   bool maint_needed = (dynamic_global_props.next_maintenance_time <= next_block.timestamp);

   // trx_in_block starts from 0.
   // For real operations which are explicitly included in a transaction, op_in_trx starts from 0, virtual_op is 0.
   // For virtual operations that are derived directly from a real operation,
   //     use the real operation's (block_num,trx_in_block,op_in_trx), virtual_op starts from 1.
   // For virtual operations created after processed all transactions,
   //     trx_in_block = the_block.trsanctions.size(), op_in_trx is 0, virtual_op starts from 0.
   _current_block_num    = next_block_num;
   _current_trx_in_block = 0;

   _current_block_time   = next_block.timestamp;

   _issue_453_affected_assets.clear();

   signed_block processed_block( next_block ); // make a copy
   for( auto& trx : processed_block.transactions )
   {
      /* We do not need to push the undo state for each transaction
       * because they either all apply and are valid or the
       * entire block fails to apply.  We only need an "undo" state
       * for transactions when validating broadcast transactions or
       * when building a block.
       */
      trx.operation_results = apply_transaction( trx, skip ).operation_results;
      ++_current_trx_in_block;
   }

   // GOV-21: enforce per-block PQ signature-byte budget. A zero budget means
   // unlimited; otherwise reject blocks whose total PQ signature bytes exceed
   // maximum_signature_data_size. This prevents a block full of large PQ
   // signatures from displacing all other operations.
   uint32_t max_sig_bytes = get_global_properties().parameters.get_maximum_signature_data_size();
   if( max_sig_bytes != 0 && _pq_signature_bytes_in_block > max_sig_bytes )
   {
      FC_THROW_EXCEPTION( fc::exception,
                          "PQ signature byte budget exceeded: ${used} bytes > ${max} bytes budget",
                          ("used", _pq_signature_bytes_in_block)("max", max_sig_bytes) );
   }

   _current_op_in_trx    = 0;
   _current_virtual_op   = 0;

   const uint32_t missed = update_witness_missed_blocks( next_block );
   update_global_dynamic_data( next_block, missed );
   update_signing_witness(signing_witness, next_block);
   update_last_irreversible_block();

   process_tickets();

   // Are we at the maintenance interval?
   if( maint_needed )
      perform_chain_maintenance( next_block );

   create_block_summary(next_block);
   clear_expired_transactions();
   clear_expired_proposals();
   clear_expired_orders();
   clear_expired_force_settlements();
   clear_expired_htlcs();
   update_expired_feeds();       // this will update expired feeds and some core exchange rates
   update_core_exchange_rates(); // this will update remaining core exchange rates
   update_withdraw_permissions();
   update_credit_offers_and_deals();

   // n.b., update_maintenance_flag() happens this late
   // because get_slot_time() / get_slot_at_time() is needed above
   // TODO:  figure out if we could collapse this function into
   // update_global_dynamic_data() as perhaps these methods only need
   // to be called for header validation?
   update_maintenance_flag( maint_needed );
   update_witness_schedule();
   if( !_node_property_object.debug_updates.empty() )
      apply_debug_updates();

   // notify observers that the block has been applied
   notify_applied_block( processed_block ); // emit
   _applied_ops.clear();

   notify_changed_objects();
} FC_CAPTURE_AND_RETHROW( (next_block.block_num()) )  } // GCOVR_EXCL_LINE

/**
 * @note if a @c processed_transaction is passed in, it is cast into @c signed_transaction here.
 *       It also means that the @c operation_results field is ignored by consensus, although it
 *       is a part of block data.
 */
processed_transaction database::apply_transaction(const signed_transaction& trx, uint32_t skip)
{
   processed_transaction result;
   detail::with_skip_flags( *this, skip, [&]()
   {
      result = _apply_transaction(trx);
   });
   return result;
}

// Visitor to sum up all operation fees for PQ signature data fee calculation
struct operation_fee_summing_visitor
{
   using result_type = share_type;
   share_type operator()( const auto& op ) const { return op.fee.amount; }
};

processed_transaction database::_apply_transaction(const signed_transaction& trx)
{ try {
   uint32_t skip = get_node_properties().skip_flags;

   trx.validate();

   auto& trx_idx = get_mutable_index_type<transaction_index>();
   const chain_id_type& chain_id = get_chain_id();
   if( 0 == (skip & skip_transaction_dupe_check) )
   {
      GRAPHENE_ASSERT( trx_idx.indices().get<by_trx_id>().find(trx.id()) == trx_idx.indices().get<by_trx_id>().end(),
                       duplicate_transaction,
                       "Transaction '${txid}' is already in the database",
                       ("txid",trx.id()) );
   }
   transaction_evaluation_state eval_state(this);
   const chain_parameters& chain_parameters = get_global_properties().parameters;
   eval_state._trx = &trx;

   // GOV-6: pq_any_verified must be declared before the skip-signatures block
   // so it's visible both to verify_authority() (inside) and to the sunset guard
   // check (outside, after the block closes).
   bool pq_any_verified = false;

   if( 0 == (skip & skip_transaction_signatures) )
   {
      bool allow_non_immediate_owner = ( head_block_time() >= HARDFORK_CORE_584_TIME );
      auto get_active = [this]( account_id_type id ) { return &id(*this).active; };
      auto get_owner  = [this]( account_id_type id ) { return &id(*this).owner;  };
      auto get_custom = [this]( account_id_type id, const operation& op, rejected_predicate_map* rejects ) {
         return get_viable_custom_authorities(id, op, rejects);
      };

      // BTS-PQ-1: Construct PQ signature store from transaction's PQ signatures
      const auto& chain_params = get_global_properties().parameters;
      graphene::protocol::pq_signature_store pq_sigs(
          chain_params.get_maximum_signature_count(),  // max_count from derived chain parameters
          chain_params.get_maximum_signature_data_size(),  // max_bytes from chain parameters
          chain_params.get_disabled_pq_schemes(),  // disabled PQ scheme tags (R3-CA-02)
          &trx.pq_preverified_tokens()  // GOV-21: reuse parallel precompute tokens
      );

      // Add PQ signatures from transaction to the store (if in current format)
      if( !trx.pq_signatures.value.empty() )
      {
          for( const auto& pq_sig : trx.pq_signatures.value )
          {
              pq_sigs.add( pq_sig );
          }
      }

      trx.verify_authority(chain_id, get_active, get_owner, get_custom, allow_non_immediate_owner,
                           MUST_IGNORE_CUSTOM_OP_REQD_AUTHS(head_block_time()),
                           get_global_properties().parameters.max_authority_depth,
                           &pq_sigs,
                           &pq_any_verified );

      // BTS-PQ-1: PQ signature data fee per byte of PQ signature data beyond classical 65 bytes.
      // The pq_signature_data_fee chain parameter specifies the additional fee per byte of PQ
      // signature data. Only bytes beyond the classical 65-byte signature are billable.
      if( !trx.pq_signatures.value.empty() )
      {
         uint32_t pq_fee_per_byte = chain_params.get_pq_signature_data_fee();
         if( pq_fee_per_byte > 0 )
         {
            size_t pq_sig_bytes = 0;
            for( const auto& pq_sig : trx.pq_signatures.value )
            {
               pq_sig_bytes += pq_sig.sig().size();
            }
            size_t billable_bytes = pq_sig_bytes > 65 ? pq_sig_bytes - 65 : 0;
            if( billable_bytes > 0 )
            {
               share_type total_fees_paid = 0;
               for( const auto& op : trx.operations )
               {
                  total_fees_paid += op.visit( operation_fee_summing_visitor{} );
               }
               share_type required_pq_fee = static_cast<share_type>( pq_fee_per_byte ) * static_cast<share_type>( billable_bytes );
               FC_ASSERT( total_fees_paid >= required_pq_fee,
                          "Insufficient fee for PQ signature data",
                          ("total_fees_paid", total_fees_paid)("required_pq_fee", required_pq_fee) );
            }
         }
      }
   }

   // GOV-21: accumulate PQ signature bytes for per-block budget enforcement.
   if( !trx.pq_signatures.value.empty() )
   {
      uint64_t trx_pq_bytes = 0;
      for( const auto& pq_sig : trx.pq_signatures.value )
         trx_pq_bytes += 1 + 32 + pq_sig.sig().size();  // tag + key_ref + sig (matching pq_signature_store)
      add_pq_signature_bytes( trx_pq_bytes );
   }

   // Fork-gated sunset guard: reject legacy-only signature transactions after
   // sunset T (pq_authority_deadline) or when PQ emergency sunset is set.
   // Transactions must include at least one PQ signature (ML-DSA-87 or hybrid)
   // to be valid once the sunset deadline has passed. This check runs regardless
   // of skip flags to ensure consensus enforcement.
   //
   // A zero deadline means "not configured": until the committee sets T there is
   // no sunset, so the guard must stay inactive. Treating 0 as "1970" would
   // reject every legacy transaction on a chain that never voted a deadline.
   //
   // GLM F1: post-sunset, at least one cryptographically verified PQ signature
   // is required. When skip_transaction_signatures is not set, verify_authority()
   // (called above) already verifies all PQ signatures against authorities.
   // When skip_transaction_signatures IS set (block replay, self-generated
   // blocks), signature verification is bypassed and the PQ presence check
   // below is the best available guard.
   //
   // Consensus-safe skip flags post-sunset: skip_tapos_check, skip_merkle_check,
   // skip_transaction_dupe_check, skip_block_size_check.
   // NOT consensus-safe: skip_transaction_signatures (bypasses PQ signature
   // verification entirely).
   const auto& chain_params = get_global_properties().parameters;
   const uint32_t sunset_deadline = chain_params.get_pq_sunset_deadline();
   // BLOCKER-4: When emergency sunset is active, pq_authority_deadline must be
   // set (enforced in committee_member_evaluator::do_evaluate). Use it as the
   // fixed effective deadline instead of recomputing head_block_time +
   // maintenance_interval every block, which would keep the deadline always in
   // the future and prevent sunset_reached from ever becoming true.
   uint32_t effective_deadline = sunset_deadline;
   if( effective_deadline == 0 && chain_params.get_pq_emergency_sunset() )
   {
      effective_deadline = chain_params.get_pq_authority_deadline();
   }
   bool sunset_reached = effective_deadline != 0 &&
                          head_block_time() >= fc::time_point_sec( effective_deadline );
   if( sunset_reached )
   {
      if( !(skip & skip_transaction_signatures) )
      {
         // GOV-6: verification ran above, so require at least one
         // cryptographically verified PQ signature. Presence alone (a dummy
         // envelope) is not enough post-sunset.
         if( !pq_any_verified )
            FC_THROW_EXCEPTION( tx_legacy_sig_rejected,
                                "Legacy-only secp256k1 signatures rejected after PQ sunset deadline T. "
                                "Transaction must include at least one cryptographically verified "
                                "PQ signature (ML-DSA-87 or hybrid)." );
      }
      else
      {
         // Verification bypassed (block replay / self-generated blocks):
         // structural presence guard only.
         if( trx.has_only_legacy_signatures() )
            FC_THROW_EXCEPTION( tx_legacy_sig_rejected,
                                "Legacy-only secp256k1 signatures rejected after PQ sunset deadline T. "
                                "Transaction must include at least one PQ signature (ML-DSA-87 or hybrid)." );

         // AD-10-002: malformed PQ signature objects cannot satisfy the guard.
         // Require structurally valid PQ signatures (known tag, correct size)
         // even when cryptographic verification is bypassed.
         if( !trx.pq_signatures.value.empty() )
         {
            for( const auto& pq_sig : trx.pq_signatures.value )
            {
               uint8_t tag = pq_sig.which();
               const std::vector<char>& sig = pq_sig.sig();

               uint32_t expected_size = 0;
               switch( tag )
               {
                  case 0: expected_size = fc::ML_DSA_87_SIGNATURE_SIZE; break;
                  case 1: expected_size = 0; break;  // ML-DSA-65 reserved
                  case 2: expected_size = 0; break;  // SLH-DSA variable size
                  case 3: expected_size = fc::HYBRID_SIGNATURE_SIZE; break;
                  default:
                     FC_THROW_EXCEPTION( fc::exception,
                                         "Malformed PQ signature: unsupported tag ${t} when verification skipped",
                                         ("t", (int)tag) );
               }

               if( expected_size > 0 && sig.size() != expected_size )
                  FC_THROW_EXCEPTION( fc::exception,
                                      "Malformed PQ signature: wrong size for tag ${t} (expected ${e}, got ${a})",
                                      ("t", (int)tag)("e", expected_size)("a", sig.size()) );
            }
         }
      }
   }

   //Skip all manner of expiration and TaPoS checking if we're on block 1; It's impossible that the transaction is
   //expired, and TaPoS makes no sense as no blocks exist.
   if( BOOST_LIKELY(head_block_num() > 0) )
   {
      if( 0 == (skip & skip_tapos_check) )
      {
         const auto& tapos_block_summary = block_summary_id_type( trx.ref_block_num )(*this);

         //Verify TaPoS block summary has correct ID prefix, and that this block's time is not past the expiration
         FC_ASSERT( trx.ref_block_prefix == tapos_block_summary.block_id._hash[1].value() );
      }

      fc::time_point_sec now = head_block_time();

      FC_ASSERT( trx.expiration <= now + chain_parameters.maximum_time_until_expiration, "",
                 ("trx.expiration",trx.expiration)("now",now)("max_til_exp",chain_parameters.maximum_time_until_expiration));
      FC_ASSERT( now <= trx.expiration, "", ("now",now)("trx.exp",trx.expiration) );
      if ( 0 == (skip & skip_block_size_check ) ) // don't waste time on replay
         FC_ASSERT( head_block_time() <= HARDFORK_CORE_1573_TIME
               || trx.get_packed_size() <= chain_parameters.maximum_transaction_size,
               "Transaction exceeds maximum transaction size." );
   }

   //Insert transaction into unique transactions database.
   if( 0 == (skip & skip_transaction_dupe_check) )
   {
      create<transaction_history_object>([&trx](transaction_history_object& transaction) {
         transaction.trx_id = trx.id();
         transaction.trx = trx;
      });
   }

   eval_state.operation_results.reserve(trx.operations.size());

   //Finally process the operations
   processed_transaction ptrx(trx);
   _current_op_in_trx = 0;
   for( const auto& op : ptrx.operations )
   {
      _current_virtual_op = 0;
      eval_state.operation_results.emplace_back(apply_operation(eval_state, op, false)); // This is NOT a virtual op
      ++_current_op_in_trx;
   }
   ptrx.operation_results = std::move(eval_state.operation_results);

   // Make sure there is no unpaid samet fund debt
   const auto& samet_fund_idx = get_index_type<samet_fund_index>().indices().get<by_unpaid>();
   FC_ASSERT( samet_fund_idx.empty() || samet_fund_idx.begin()->unpaid_amount == 0,
              "Unpaid SameT Fund debt detected" );

   return ptrx;
} FC_CAPTURE_AND_RETHROW( (trx) ) } // GCOVR_EXCL_LINE

operation_result database::apply_operation( transaction_evaluation_state& eval_state, const operation& op,
                                            bool is_virtual /* = true */ )
{ try {
   int i_which = op.which();
   uint64_t u_which = uint64_t( i_which );
   FC_ASSERT( i_which >= 0, "Negative operation tag in operation ${op}", ("op",op) );
   FC_ASSERT( u_which < _operation_evaluators.size(), "No registered evaluator for operation ${op}", ("op",op) );
   unique_ptr<op_evaluator>& eval = _operation_evaluators[ u_which ];
   FC_ASSERT( eval, "No registered evaluator for operation ${op}", ("op",op) );
   auto op_id = push_applied_operation( op, is_virtual );
   auto result = eval->evaluate( eval_state, op, true );
   set_applied_operation_result( op_id, result );
   return result;
} FC_CAPTURE_AND_RETHROW( (op) ) } // GCOVR_EXCL_LINE

operation_result database::try_push_virtual_operation( transaction_evaluation_state& eval_state, const operation& op )
{
   operation_validate( op );

   // Note: these variables could be updated during the apply_operation() call
   size_t old_applied_ops_size = _applied_ops.size();
   auto old_vop = _current_virtual_op;

   try
   {
      undo_session_nesting_guard guard( _undo_session_nesting_depth, *this );
      if( _undo_db.size() >= _undo_db.max_size() )
         _undo_db.set_max_size( _undo_db.size() + 1 );
      auto temp_session = _undo_db.start_undo_session(true);
      auto result = apply_operation( eval_state, op ); // This is a virtual operation
      temp_session.merge();
      return result;
   }
   catch( const fc::exception& e )
   {
      wlog( "Failed to push virtual operation ${op} at block ${n}; exception was ${e}",
            ("op", op)("n", head_block_num())("e", e.to_detail_string()) );
      _current_virtual_op = old_vop;
      _applied_ops.resize( old_applied_ops_size );
      throw;
   }
}

const witness_object& database::validate_block_header( uint32_t skip, const signed_block& next_block )const
{
   FC_ASSERT( head_block_id() == next_block.previous, "", ("head_block_id",head_block_id())("next.prev",next_block.previous) );
   FC_ASSERT( head_block_time() < next_block.timestamp, "", ("head_block_time",head_block_time())("next",next_block.timestamp)("blocknum",next_block.block_num()) );
   const witness_object& witness = next_block.witness(*this);

   if( 0 == (skip&skip_witness_signature) )
   {
      // GOV-9: When PQ serialization is active, every witness MUST have a
      // registered PQ signing key. A witness without one cannot produce a
      // valid block (classical-only blocks are rejected).
      if( is_pq_serialization_active() && !witness.pq_signing_key.valid() )
      {
         FC_ASSERT( false, "Witness ${w} has no PQ signing key registered; "
                           "PQ serialization is active. Register a PQ key "
                           "before producing blocks.",
                    ("w", witness.id) );
      }

      // Arena R3-API-06: PQ-only witness path. When PQ serialization is active
      // and the witness has a PQ signing key, the classical signature check is
      // skipped (the PQ signature below is the authority). Otherwise, classical
      // signature validation is required.
      if( witness.pq_signing_key.valid() )
      {
         FC_ASSERT( !next_block.witness_pq_signature.value.sig().empty(),
                    "PQ-registered witness produced a block without a PQ signature" );
         FC_ASSERT( next_block.validate_pq_signee( get_chain_id(), *witness.pq_signing_key ),
                    "Invalid PQ block signature" );
      }
      else
      {
         FC_ASSERT( next_block.validate_signee( static_cast<fc::ecc::public_key>(witness.signing_key) ) );
      }

      // Spec M.6 / R2-HF-04: validate state_anchor when PQ serialization is active.
      // The state_anchor is bound into the PQ signature via pq_signing_digest,
      // so it must match the recomputed state hash at this block height.
      if( is_pq_serialization_active() )
      {
         if( next_block.state_anchor.value != fc::sha256() )
         {
            fc::sha256 expected_anchor = compute_state_hash();
            FC_ASSERT( next_block.state_anchor.value == expected_anchor,
                       "Invalid state_anchor: does not match recomputed state hash",
                       ("expected", expected_anchor)("got", next_block.state_anchor.value) );
         }
      }
   }

   if( 0 == (skip&skip_witness_schedule_check) )
   {
      uint32_t slot_num = get_slot_at_time( next_block.timestamp );
      FC_ASSERT( slot_num > 0 );

      witness_id_type scheduled_witness = get_scheduled_witness( slot_num );

      FC_ASSERT( next_block.witness == scheduled_witness, "Witness produced block at wrong time",
                 ("block witness",next_block.witness)("scheduled",scheduled_witness)("slot_num",slot_num) );
   }

   return witness;
}

void database::create_block_summary(const signed_block& next_block)
{
   block_summary_id_type sid(next_block.block_num() & 0xffff );
   modify( sid(*this), [&](block_summary_object& p) {
         p.block_id = next_block.id();
   });
}

void database::add_checkpoints( const flat_map<uint32_t,block_id_type>& checkpts )
{
   for( const auto& i : checkpts )
      _checkpoints[i.first] = i.second;
}

bool database::before_last_checkpoint()const
{
   return (_checkpoints.size() > 0) && (_checkpoints.rbegin()->first >= head_block_num());
}


static const uint32_t skip_expensive = database::skip_transaction_signatures | database::skip_witness_signature
                                       | database::skip_merkle_check | database::skip_transaction_dupe_check;

template<typename Trx>
void database::_precompute_parallel( const Trx* trx, const size_t count, const uint32_t skip )const
{
   for( size_t i = 0; i < count; ++i, ++trx )
   {
      trx->validate(); // TODO - parallelize wrt confidential operations
      if( 0 == (skip & skip_block_size_check) )
         trx->get_packed_size();
      if( 0 == (skip&skip_transaction_dupe_check) )
         trx->id();
      trx->clear_pq_preverified();
      if( 0 == (skip&skip_transaction_signatures) )
      {
         const chain_id_type chain_id = get_chain_id();
         trx->get_signature_keys( chain_id );

         // GLM F18: Pre-verify PQ signatures in parallel to avoid serial ML-DSA-87
         // verification on the _apply_transaction block-push critical path.
         if( !trx->pq_signatures.value.empty() && is_pq_serialization_active() )
         {
            auto get_active = [this]( account_id_type id ) { return &id(*this).active; };
            auto get_owner  = [this]( account_id_type id ) { return &id(*this).owner; };

            // Resolve which PQ authority keys match this transaction's signatures.
            // get_signature_keys_pq walks required authorities and returns keys whose
            // key_id() matches a signature key_ref.
            set<pq_public_key_type> pq_keys = trx->get_signature_keys_pq(
               get_active, get_owner, true );

            // Verify each ML-DSA-87 signature against the BSIP-147 per-key
            // message (PLAN I1): SHA-256(pq_leg_digest || key_id), where
            // pq_leg_digest = SHA-256("BTS-PQ-HYBRID/v1" || chain_id || tx_digest)
            // and tx_digest excludes pq_signatures. This is byte-identical to the
            // message check_authority() verifies, so the pre-verifier can never
            // disagree with the authority check.
            // Each signature is verified independently, so this is parallel-safe.
            // GOV-21: on success, record a token on the transaction so the
            // serial _apply_transaction path skips repeating the verify.
            const fc::sha256 pq_leg_digest = trx->pq_leg_digest( chain_id );
            for( const auto& sig : trx->pq_signatures.value )
            {
               if( sig._tag != 0 )
                  continue; // only ML-DSA-87 (tag 0) is cryptographically verifiable here
               auto pk_it = std::find_if( pq_keys.begin(), pq_keys.end(),
                  [&sig]( const pq_public_key_type& k ) { return k.key_id() == sig.key_ref(); } );
               if( pk_it == pq_keys.end() )
                  continue; // no matching authority key; verify_authority will reject
               fc::sha256::encoder per_key_enc;
               fc::raw::pack( per_key_enc, pq_leg_digest );
               fc::raw::pack( per_key_enc, sig.key_ref() );
               const fc::sha256 per_key_message = per_key_enc.result();
               fc::mldsa87_public_key mldsa_pk( pk_it->data() );
               bool ok = fc::pq_single_verify(
                  mldsa_pk,
                  std::vector<char>( per_key_message.data(), per_key_message.data() + 32 ),
                  sig.sig() );
               FC_ASSERT( ok, "PQ signature pre-verification failed for key_ref ${kr}",
                          ("kr", sig.key_ref()) );
               trx->mark_pq_preverified( sig, chain_id );
            }
         }
      }
   }
}

fc::future<void> database::precompute_parallel( const signed_block& block, const uint32_t skip )const
{ try {
   std::vector<fc::future<void>> workers;
   if( !block.transactions.empty() )
   {
      if( (skip & skip_expensive) == skip_expensive )
         _precompute_parallel( &block.transactions[0], block.transactions.size(), skip );
      else
      {
         uint32_t chunks = fc::asio::default_io_service_scope::get_num_threads();
         uint32_t chunk_size = ( block.transactions.size() + chunks - 1 ) / chunks;
         workers.reserve( chunks + 1 );
         for( size_t base = 0; base < block.transactions.size(); base += chunk_size )
            workers.push_back( fc::do_parallel( [this,&block,base,chunk_size,skip] () {
               _precompute_parallel( &block.transactions[base],
                                     ( ( base + chunk_size ) < block.transactions.size() ) ? chunk_size
                                                 : ( block.transactions.size() - base ),
                                     skip );
            }) );
      }
   }

   if( 0 == (skip&skip_witness_signature) )
      workers.push_back( fc::do_parallel( [&block] () { block.signee(); } ) );
   if( 0 == (skip&skip_merkle_check) )
      block.calculate_merkle_root();
   block.id();

   if( workers.empty() )
      return fc::future< void >( fc::promise< void >::create( true ) );

   auto first = workers.begin();
   auto worker = first;
   while( ++worker != workers.end() )
      worker->wait();
   return *first;
} FC_LOG_AND_RETHROW() }

fc::future<void> database::precompute_parallel( const precomputable_transaction& trx )const
{
   return fc::do_parallel([this,&trx] () {
      _precompute_parallel( &trx, 1, skip_nothing );
   });
}

//------------------------------------------------------------------------------
// Task 3.3: Canonical State Hash (BSIP-145)
//------------------------------------------------------------------------------
// FIXME (GOV-12 / Spec §4.6 / BSIP-145): CNSA 2.0 names SHA-384 as the hash
// for the post-quantum suite, but compute_state_hash() uses fc::sha256 (32B)
// to stay byte-compatible with the pinned cross-language vector:
//   - tests/tests/state_hash_tests.cpp  (two_serializers_agree_on_fixed_object_dump,
//     SELFTEST_EXPECTED = 3ee6863c...)
//   - tooling/state_hash_reference.py   (--selftest, SELFTEST_EXPECTED)
// Changing the algorithm is a consensus-critical decision: it breaks every
// state_hash test, the Python reference, and the anchor value itself. Do not
// change it here. If Spec §4.6 is ratified for SHA-384, regenerate both pins
// together and re-run state_hash_tests plus
//   python3 tooling/state_hash_reference.py --selftest
// This function is O(total-state) per block; incremental/checkpoint hashing is
// deferred to Fork 2 (see compute_state_hash_for_block below).
fc::sha256 database::compute_state_hash()const
{
   try {
      fc::sha256::encoder h;

      // Per BSIP-145: iterate over protocol space (1) then implementation
      // space (2). Within each space, iterate by type_id, then by object ID.
      // Pack each object under pq_format::current.
      // Excluded objects (BSIP-145 exclusion table):
      //   1.11 operation_history
      //   2.7  transaction_history
      //   2.8  block_summary
      //   2.9  account_history

      const auto excluded = []( uint8_t space_id, uint8_t type_id ) -> bool {
         return ( space_id == 1 && type_id == 11 ) ||  // operation_history
                ( space_id == 2 && type_id == 7 )  ||  // transaction_history
                ( space_id == 2 && type_id == 8 )  ||  // block_summary
                ( space_id == 2 && type_id == 9 );     // account_history
      };

      // Select PQ current format for the hash (BSIP-145 requires full PQ bytes)
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );

      for_each_index( [&]( uint8_t space_id, uint8_t type_id, const index& idx ) {
         if( excluded( space_id, type_id ) )
            return;
         idx.inspect_all_objects( [&]( const object& obj ) {
            // PLAN I2: commit full object contents through the canonical
            // packer. Packing the base object would only write its id.
            obj.pack_state( h );
         });
      });

      // Hash chain ID as domain separator
      fc::raw::pack( h, get_chain_id() );

      return h.result();
   }
   catch( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

fc::sha256 database::compute_state_hash_for_block( uint32_t block_num )const
{
   try {
      auto blk = fetch_block_by_number( block_num );
      if( !blk )
         FC_THROW_EXCEPTION( fc::exception, "Block ${n} not found", ("n", block_num) );

      // Compute state hash as of this block
      fc::sha256::encoder h;

      // Hash block header
      fc::raw::pack( h, static_cast<const graphene::protocol::block_header&>( *blk ) );

      // Hash chain parameters from global properties
      const auto& props = get_global_properties();
      fc::raw::pack( h, props.parameters );

      // Note: For historical block state hash, we would need to reconstruct
      // the state as of that block. This simplified version uses the current
      // state for witnesses/committee/assets.

      // DEFERRED TO FORK 2 (AX-R10): full canonical state hashing (SHA-384
      // family, canonical ordering, two-serializer agreement) is deferred to
      // Fork 2. Until then this is a placeholder that hashes the block header,
      // the current chain parameters, and the chain id. It is NOT used for any
      // consensus-critical purpose: the anchor validated in
      // validate_block_header() (db_block.cpp:1347-1354) uses
      // compute_state_hash() on pre-block state instead.

      // Hash chain ID
      fc::raw::pack( h, get_chain_id() );

      return h.result();
   }
   catch( const fc::exception& e )
   {
      edump((e.to_detail_string()));
      throw;
   }
}

} }
