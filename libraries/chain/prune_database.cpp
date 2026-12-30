/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Prune database implementation (Phase 3, §7).
 *
 * Prunes block_log and undo below oldest trusted pin, and history objects
 * below retention horizon. Opt-in per operator, forever.
 */

#include <graphene/chain/prune_database.hpp>
#include <graphene/chain/pruning_policy.hpp>
#include <graphene/chain/database.hpp>

#include <fc/exception/exception.hpp>

namespace graphene { namespace chain { namespace cse {

uint64_t prune_block_log_and_undo( database& db, uint32_t prune_below_block_num )
{
   // Undo history only spans the recent undo window (GRAPHENE_MAX_UNDO_HISTORY);
   // blocks below it carry no undo data by construction. Truncating the block
   // log is therefore the whole job.
   return db.prune_block_log( prune_below_block_num );
}

uint64_t prune_history_objects( database& db, uint32_t horizon_block )
{
   return db.prune_core_history_objects( horizon_block );
}

} } } // namespace graphene::chain::cse
