/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Background validation for Prunable Witness Nodes (Phase 2, §6).
 *
 * Two-chainstate arrangement: load the snapshot, validate forward
 * immediately, replay older history in a second chainstate, compare
 * digests at the base, then collapse to a single indistinguishable-from-
 * IBD chainstate.
 */

#pragma once

#include <cstdint>
#include <string>

namespace graphene { namespace chain { namespace cse {

/// Result of background validation.
struct background_validation_result {
   bool  digests_match = false;   // snapshot digest vs replayed digest
   bool  collapsed = false;       // successfully collapsed to single chainstate
   std::string error_message;
};

/**
 * Run background validation: validate forward from snapshot immediately,
 * while replaying older history in a second chainstate. Compare digests
 * at the base; if they match, collapse to a single chainstate.
 *
 * Returns background_validation_result with digests_match=true on success.
 */
background_validation_result run_background_validation(
   const std::string& snapshot_path,
   const std::string& block_log_path );

}}} // namespace graphene::chain::cse
