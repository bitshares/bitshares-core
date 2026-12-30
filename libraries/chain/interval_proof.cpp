/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Interval validity proof implementation (Phase 5, §10).
 * 
 * Uses STARK backend for proving/verification.
 */

#include <graphene/chain/interval_proof.hpp>
#include <graphene/chain/stark_backend.hpp>

namespace graphene { namespace chain { namespace cse {

interval_proof_verification_result verify_interval_proof(
   const interval_validity_proof& proof )
{
   // Use STARK backend for verification
   return verify_interval_proof_stark(proof);
}

} } } // namespace graphene::chain::cse
