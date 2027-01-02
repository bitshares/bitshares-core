/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Protocol-space CSE-1 object decoders (§2.3 rule 1).
 */

#pragma once

#include <graphene/chain/cse_object_decoder.hpp>

namespace graphene { namespace chain { namespace cse {

/// Register all protocol-space (1.x.x) object decoders.
void register_protocol_decoders(cse_object_decoder_registry& registry);

}}} // namespace graphene::chain::cse
