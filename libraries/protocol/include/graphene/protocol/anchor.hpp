/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Anchor protocol types for Prunable Witness Nodes (§4.3 of BSIP).
 *
 * anchor_record_v1 is carried in block_header.extensions starting at the
 * Phase 1 hardfork. It is the primary consensus-critical structure for
 * state anchoring: it binds a state digest (MuHash) to a specific block
 * height and chains to the previous anchor via prev_anchor_hash.
 */

#pragma once

#include <cstdint>
#include <string>

#include <fc/crypto/ripemd160.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/reflect/reflect.hpp>

namespace graphene { namespace protocol {

/// A single state anchor record, carried in block_header.extensions (§4.3).
struct anchor_record_v1 {
   uint8_t   cse_version = 1;           // CSE-1 encoding version
   uint8_t   anchor_version = 1;        // anchor record format version
   uint32_t  anchor_height = 0;         // maintenance boundary height
   fc::ripemd160 anchor_block_id;       // block id at anchor height
   fc::sha256  state_muhash;            // MuHash digest of canonical state
   fc::sha256  state_mmr_root;          // optional MMR root (zero if absent)
   uint64_t  object_count = 0;          // number of objects in state
   fc::sha256  prev_anchor_hash;        // hash of previous anchor record
   uint32_t  attestation_height = 0;    // height at which attestations aggregated
};

/// Type tag for anchor_record_v1 inside future_extensions variant.
// Defined here so it can be referenced by both base.hpp and chain code.

} } // graphene::protocol

FC_REFLECT( graphene::protocol::anchor_record_v1,
            (cse_version)(anchor_version)(anchor_height)(anchor_block_id)
            (state_muhash)(state_mmr_root)(object_count)(prev_anchor_hash)
            (attestation_height) )
