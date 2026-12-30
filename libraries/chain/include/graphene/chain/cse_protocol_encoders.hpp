/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Protocol-space CSE-1 encoder registration (§2.3 rule 1).
 */

#pragma once

#include <graphene/chain/cse_field_table.hpp>

namespace graphene { namespace chain { namespace cse {

/// Register all protocol-space (1.x.x) object encoders.
void register_protocol_encoders(cse_object_codec& codec);

/// Register all implementation-space (2.x.x) object encoders.
void register_implementation_encoders(cse_object_codec& codec);

}}} // namespace graphene::chain::cse
