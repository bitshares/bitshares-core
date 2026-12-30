/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * State snapshot boot for Prunable Witness Nodes (Phase 2, §6-8).
 *
 * Loads a signed state artifact + headers, verifies the digest against
 * state_muhash, then validates forward from the snapshot. Trust is placed
 * in the explicit operator pin, not implicit.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <map>

#include <fc/container/flat.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/ripemd160.hpp>

#include <graphene/protocol/anchor.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/chain/snapshot_format.hpp>

namespace graphene { namespace chain {

class database;

namespace cse {

using verified_snapshot = ::graphene::chain::cse::verified_snapshot;

/**
 * Verify a state snapshot against its anchor.
 *
 * Client order of operations (§8):
 *   1. Verify attestation signatures against witness_schedule at anchor_height.
 *   2. Verify anchor_block_id is in header chain and at or below LIB.
 *   3. Verify manifest against anchor before downloading any segment.
 *   4. Verify each segment against manifest, fold, compare to state_muhash.
 *   5. Only then apply.
 *
 * Returns a verified_snapshot on success. Throws fc::exception on failure.
 *
 * @param db Database for steps 1-2 (witness schedule, header chain, LIB).
 * @param snapshot_path Path to the snapshot file.
 * @param manifest_path Unused (manifest is carried inside the snapshot file).
 * @param anchor_height Height of the anchor to verify against.
 */
verified_snapshot verify_state_snapshot(
   class database* db,
   const std::string& snapshot_path,
   const std::string& manifest_path,
   uint32_t anchor_height );

/// Apply verified snapshot to database
bool apply_state_snapshot(class database& db, const verified_snapshot& snap);

/**
 * Generate snapshot segments from the current database state.
 *
 * Iterates all CSE-1 include-set object types, CSE-1 encodes each object
 * via its registered encoder, and groups them into segments of roughly
 * equal size. Returns segments in canonical type(4 LE) + length(8 LE) +
 * payload form.
 *
 * Used by get_state_manifest/get_state_segment API methods to serve
 * snapshot data to syncing clients (§8).
 */
std::vector<std::vector<char>> generate_state_segments(
   class database* db, uint32_t anchor_height );

/// Information about a state anchor for get_state_anchor API (§8).
struct state_anchor_info {
   protocol::anchor_record_v1   anchor_record;
   fc::flat_set<graphene::protocol::account_id_type>    attesting_witnesses;
   fc::flat_set<graphene::protocol::witness_id_type>    active_witnesses;
   bool                         is_final = false;
   bool                         is_pinned = false;
   uint32_t                     challenge_window_end = 0;
   uint32_t                     creation_height = 0;
};

/// Look up a state anchor by height. Returns empty info if not found.
state_anchor_info get_state_anchor_info(
   class database* db, uint32_t anchor_height );

} } } // namespace graphene::chain::cse

FC_REFLECT( graphene::chain::cse::state_anchor_info,
            (anchor_record)(attesting_witnesses)(active_witnesses)
            (is_final)(is_pinned)(challenge_window_end)(creation_height) )
