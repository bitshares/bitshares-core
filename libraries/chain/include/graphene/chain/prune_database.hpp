/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Prune database operations for Prunable Witness Nodes (Phase 3, §7).
 *
 * Prunes block_log and undo below the oldest trusted pin, and history-only
 * object types below the retention horizon. Opt-in per operator, forever.
 */

#pragma once

#include <cstdint>

namespace graphene { namespace chain {

class database;

namespace cse {

/// Prune block_log and undo entries strictly below the given block number
/// (the oldest trusted pin minus the reorg margin). Returns entries pruned.
/// Throws fc::exception if any invariant would be violated.
uint64_t prune_block_log_and_undo( database& db, uint32_t prune_below_block_num );

/// Prune core history-only object types (1.11.x, 2.9.x, 2.7.x) below the
/// horizon block. Returns the number of objects pruned.
uint64_t prune_history_objects( database& db, uint32_t horizon_block );

} } } // namespace graphene::chain::cse
