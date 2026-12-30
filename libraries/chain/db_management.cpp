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

#include <graphene/chain/chain_property_object.hpp>
#include <graphene/chain/prune_database.hpp>
#include <graphene/chain/pruning_policy.hpp>
#include <graphene/chain/state_snapshot.hpp>
#include <graphene/chain/witness_schedule_object.hpp>
#include <graphene/chain/special_authority_object.hpp>
#include <graphene/chain/operation_history_object.hpp>
#include <graphene/chain/transaction_history_object.hpp>

#include <graphene/protocol/fee_schedule.hpp>

#include <fc/io/fstream.hpp>

#include <fstream>
#include <functional>
#include <iostream>
#include <queue>
#include <tuple>

namespace graphene { namespace chain {

database::database()
{
   initialize_indexes();
   initialize_evaluators();
}

database::~database()
{
   clear_pending();
}

void database::reindex( fc::path data_dir )
{ try {
   auto last_block = _block_id_to_block.last();
   if( !last_block ) {
      elog( "!no last block" );
      edump((last_block));
      return;
   }
   if( last_block->block_num() <= head_block_num()) return;

   ilog( "reindexing blockchain" );
   auto start = fc::time_point::now();
   const auto last_block_num = last_block->block_num();
   uint32_t undo_point = last_block_num < GRAPHENE_MAX_UNDO_HISTORY ? 0 : (last_block_num - GRAPHENE_MAX_UNDO_HISTORY);

   ilog( "Replaying blocks, starting at ${next}...", ("next",head_block_num() + 1) );
   if( head_block_num() >= undo_point )
   {
      if( head_block_num() > 0 )
         _fork_db.start_block( *fetch_block_by_number( head_block_num() ) );
   }
   else
      _undo_db.disable();

   uint32_t skip = node_properties().skip_flags;

   size_t total_block_size = _block_id_to_block.total_block_size();
   const auto& gpo = get_global_properties();
   std::queue< std::tuple< size_t, signed_block, fc::future< void > > > blocks;
   uint32_t next_block_num = head_block_num() + 1;
   uint32_t i = next_block_num;
   while( next_block_num <= last_block_num || !blocks.empty() )
   {
      if( next_block_num <= last_block_num && blocks.size() < 20 )
      {
         const size_t processed_block_size = _block_id_to_block.blocks_current_position();
         fc::optional< signed_block > block = _block_id_to_block.fetch_by_number( next_block_num );
         ++next_block_num;
         if( block.valid() )
         {
            if( block->timestamp >= (last_block->timestamp - gpo.parameters.maximum_time_until_expiration) )
               skip &= (uint32_t)(~skip_transaction_dupe_check);
            blocks.emplace( processed_block_size, std::move(*block), fc::future<void>() );
            std::get<2>(blocks.back()) = precompute_parallel( std::get<1>(blocks.back()), skip );
         }
         else
         {
            wlog( "Reindexing terminated due to gap:  Block ${i} does not exist!", ("i", i) );
            uint32_t dropped_count = 0;
            while( true )
            {
               fc::optional< block_id_type > last_id = _block_id_to_block.last_id();
               // this can trigger if we attempt to e.g. read a file that has block #2 but no block #1
               // OR
               // we've caught up to the gap
               if( !last_id.valid() || block_header::num_from_id( *last_id ) <= i )
                  break;
               _block_id_to_block.remove( *last_id );
               ++dropped_count;
            }
            wlog( "Dropped ${n} blocks from after the gap", ("n", dropped_count) );
            next_block_num = last_block_num + 1; // don't load more blocks
         }
      }
      else
      {
         std::get<2>(blocks.front()).wait();
         const signed_block& block = std::get<1>(blocks.front());

         if( i % 10000 == 0 )
         {
            std::stringstream bysize;
            std::stringstream bynum;
            size_t current_pos = std::get<0>(blocks.front());
            if( current_pos > total_block_size )
               total_block_size = current_pos;
            bysize << std::fixed << std::setprecision(5) << (100 * double(current_pos) / total_block_size);
            bynum << std::fixed << std::setprecision(5) << (100 * double(i) / last_block_num);
            ilog(
               "   [by size: ${size}%   ${processed} of ${total}]   [by num: ${num}%   ${i} of ${last}]",
               ("size", bysize.str())
               ("processed", current_pos)
               ("total", total_block_size)
               ("num", bynum.str())
               ("i", i)
               ("last", last_block_num)
            );
         }
         if( i == undo_point )
         {
            ilog( "Writing object database to disk at block ${i}, please DO NOT kill the program", ("i", i) );
            flush();
            ilog( "Done writing object database to disk" );
         }
         if( i < undo_point )
            apply_block( block, skip );
         else
         {
            _undo_db.enable();
            push_block( block, skip );
         }
         blocks.pop();
         ++i;
      }
   }
   _undo_db.enable();
   auto end = fc::time_point::now();
   ilog( "Done reindexing, elapsed time: ${t} sec", ("t",double((end-start).count())/1000000.0 ) );
} FC_CAPTURE_AND_RETHROW( (data_dir) ) }

void database::wipe(const fc::path& data_dir, bool include_blocks)
{
   ilog("Wiping database", ("include_blocks", include_blocks));
   if (_opened) {
     close();
   }
   object_database::wipe(data_dir);
   if( include_blocks )
      fc::remove_all( data_dir / "database" );
}

void database::open(
   const fc::path& data_dir,
   std::function<genesis_state_type()> genesis_loader,
   const std::string& db_version)
{
   try
   {
      bool wipe_object_db = false;
      if( !fc::exists( data_dir / "db_version" ) )
         wipe_object_db = true;
      else
      {
         std::string version_string;
         fc::read_file_contents( data_dir / "db_version", version_string );
         wipe_object_db = ( version_string != db_version );
      }
      if( wipe_object_db ) {
          ilog("Wiping object_database due to missing or wrong version");
          object_database::wipe( data_dir );
          std::ofstream version_file( (data_dir / "db_version").generic_string().c_str(),
                                      std::ios::out | std::ios::binary | std::ios::trunc );
          version_file.write( db_version.c_str(), db_version.size() );
          version_file.close();
      }

      object_database::open(data_dir);

      _block_id_to_block.open(data_dir / "database" / "block_num_to_block");
      _block_id_to_block.set_format_provider(
         [this]( uint32_t block_num ) { return serialization_format_for_block( block_num ); } );

      if( !find(global_property_id_type()) )
         init_genesis(genesis_loader());
      else
      {
         _p_core_asset_obj = &get( asset_id_type() );
         _p_core_dynamic_data_obj = &get( asset_dynamic_data_id_type() );
         _p_global_prop_obj = &get( global_property_id_type() );
         _p_chain_property_obj = &get( chain_property_id_type() );
         _p_dyn_global_prop_obj = &get( dynamic_global_property_id_type() );
         _p_witness_schedule_obj = &get( witness_schedule_id_type() );
      }

      fc::optional<block_id_type> last_block = _block_id_to_block.last_id();
      if( last_block.valid() )
      {
         FC_ASSERT( *last_block >= head_block_id(),
                    "last block ID does not match current chain state",
                    ("last_block->id", last_block)("head_block_id",head_block_num()) );
         reindex( data_dir );
      }
      _opened = true;
   }
   FC_CAPTURE_LOG_AND_RETHROW( (data_dir) )
}

void database::open_from_snapshot(
   const fc::path& data_dir,
   const fc::path& snapshot_path,
   std::function<genesis_state_type()> genesis_loader,
   const std::string& db_version )
{
   try
   {
      ilog( "Loading state snapshot from ${p}", ("p", snapshot_path) );

      // Phase 2: Verify state snapshot against anchor
      auto verified_snapshot = graphene::chain::cse::verify_state_snapshot(
         this,
         snapshot_path.generic_string(),
         "", // manifest_path - would be derived from snapshot_path
         0 // anchor_height - would be derived from manifest
      );

      if( !verified_snapshot.verified )
      {
         wlog( "State snapshot verification failed, falling back to genesis replay" );
         open( data_dir, genesis_loader, db_version );
         return;
      }

      // Apply state segments to the database
      // This requires implementing CSE-1 decoding + object creation
      // For now, fall back to genesis replay
      wlog( "State snapshot apply not yet fully implemented, falling back to genesis replay" );
      open( data_dir, genesis_loader, db_version );
      return;
   }
   FC_CAPTURE_LOG_AND_RETHROW( (data_dir)(snapshot_path) )
}

void database::close(bool rewinding)
{
   if (!_opened)
      return;
   // TODO:  Save pending tx's on close()
   clear_pending();

   // pop all of the blocks that we can given our undo history, this should
   // throw when there is no more undo history to pop
   if( rewinding )
   {
      try
      {
         uint32_t cutoff = get_dynamic_global_properties().last_irreversible_block_num;

         ilog( "Rewinding from ${head} to ${cutoff}", ("head",head_block_num())("cutoff",cutoff) );
         while( head_block_num() > cutoff )
         {
            block_id_type popped_block_id = head_block_id();
            pop_block();
            _fork_db.remove(popped_block_id); // doesn't throw on missing
         }
      }
      catch ( const fc::exception& e )
      {
         wlog( "Database close unexpected exception: ${e}", ("e", e) );
      }
   }

   // Since pop_block() will move tx's in the popped blocks into pending,
   // we have to clear_pending() after we're done popping to get a clean
   // DB state (issue #336).
   clear_pending();

   ilog( "Writing object database to disk at block ${i}, please DO NOT kill the program", ("i", head_block_num()) );
   object_database::flush();
   ilog( "Done writing object database to disk" );

   object_database::close();

   if( _block_id_to_block.is_open() )
      _block_id_to_block.close();

   _fork_db.reset();

   _opened = false;

   ilog( "Database closed" );
}

void database::enable_pruning()
{
   _enable_pruning = true;
   ilog( "Pruning enabled (opt-in, Phase 3)" );
}

uint32_t database::oldest_retained_block_num() const
{
   if( !_enable_pruning || _oldest_trusted_pin == 0 )
      return 1;
   return _oldest_trusted_pin > _pruning_reorg_margin
             ? _oldest_trusted_pin - _pruning_reorg_margin
             : 1;
}

uint64_t database::prune_block_log( uint32_t below_block_num )
{
   if( !_block_id_to_block.is_open() )
      return 0;
   return _block_id_to_block.prune_below( below_block_num );
}

void database::register_history_pruner( const std::string& name,
                                        history_pruner_type pruner )
{
   _history_pruners[name] = std::move( pruner );
}

uint64_t database::prune_core_history_objects( uint32_t horizon_block )
{
   uint64_t pruned = 0;

   // 1.11 operation_history: entries whose block is below the horizon.
   // by_id order is creation order, which follows block order, so the scan
   // can stop at the first retained entry.
   // The 1.11 and 2.9 indexes are owned by the account_history plugin; a node
   // without it has nothing to prune here.
   try
   {
      std::vector< object_id_type > doomed;
      const auto& idx = get_index_type< operation_history_index >().indices().get< by_id >();
      for( const auto& o : idx )
      {
         if( o.block_num >= horizon_block )
            break;
         doomed.push_back( o.id );
      }
      for( const auto& id : doomed )
      {
         remove( get_object( id ) );
         ++pruned;
      }
   }
   catch( const fc::assert_exception& ) {} // index not present

   // 2.9 account_history: entries pointing at pruned operations.
   // The oldest retained operation ID bounds the live range.
   try
   {
      bool has_retained = false;
      uint64_t oldest_retained_instance = 0;
      const auto& op_idx = get_index_type< operation_history_index >().indices().get< by_id >();
      if( !op_idx.empty() )
      {
         has_retained = true;
         oldest_retained_instance = op_idx.begin()->id.instance();
      }

      std::vector< object_id_type > doomed;
      const auto& idx = get_index_type< account_history_index >().indices().get< by_id >();
      for( const auto& h : idx )
      {
         if( !has_retained ||
             h.operation_id.instance.value < oldest_retained_instance )
            doomed.push_back( h.id );
      }
      for( const auto& id : doomed )
      {
         remove( get_object( id ) );
         ++pruned;
      }
   }
   catch( const fc::assert_exception& ) {} // index not present

   // 2.7 transaction_history: entries already expired before the horizon
   // block time. Requires the horizon block to be available.
   {
      auto horizon = fetch_block_by_number( horizon_block );
      if( horizon )
      {
         const fc::time_point_sec horizon_time = horizon->timestamp;
         std::vector< object_id_type > doomed;
         const auto& idx = get_index_type< transaction_index >().indices().get< by_id >();
         for( const auto& t : idx )
            if( t.get_expiration() < horizon_time )
               doomed.push_back( t.id );
         for( const auto& id : doomed )
         {
            remove( get_object( id ) );
            ++pruned;
         }
      }
   }

   return pruned;
}

void database::prune_database()
{
   // Phase 3: prune below pinned anchors (§7)
   // Opt-in per operator, never mandatory.
   if ( !_enable_pruning )
      return;

   FC_ASSERT( _oldest_trusted_pin > 0,
              "Pruning requires an oldest trusted pin (--oldest-trusted-pin)" );

   // Refuse to prune while any invariant is violated (fail closed).
   const std::string invariant_error =
      cse::check_pruning_invariants( *this, _oldest_trusted_pin );
   FC_ASSERT( invariant_error.empty(),
              "Pruning invariant violated: ${e}", ("e", invariant_error) );

   const uint32_t prune_below = oldest_retained_block_num();

   uint64_t pruned = cse::prune_block_log_and_undo( *this, prune_below );
   pruned += cse::prune_history_objects( *this, _oldest_trusted_pin );

   // Plugin-owned history (market history, fills) below the same horizon.
   fc::time_point_sec horizon_time;
   if( auto b = fetch_block_by_number( _oldest_trusted_pin ) )
      horizon_time = b->timestamp;
   for( const auto& pruner : _history_pruners )
      pruned += pruner.second( _oldest_trusted_pin, horizon_time );

   // Post-prune integrity: retained state must be intact (§7).
   FC_ASSERT( cse::verify_post_prune_integrity( *this ),
              "Post-prune integrity verification failed" );

   ilog( "Pruned ${n} entries below pin ${p} (blocks retained from ${r})",
         ("n", pruned)("p", _oldest_trusted_pin)("r", prune_below) );
}

} }
