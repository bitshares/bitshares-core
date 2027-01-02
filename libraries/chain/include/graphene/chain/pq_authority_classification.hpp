#pragma once
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/sha256.hpp>
#include <cstdint>
#include <vector>
#include <string>

namespace graphene { namespace chain {

using share_type = graphene::protocol::share_type;

//------------------------------------------------------------------------------
// Task 2.5: Authority Classification and Gate G2 Metric
//
// Authorities are classified into four classes based on their key composition:
//   classical_only: classical alone >= threshold (PQ keys irrelevant or absent)
//   mixed:          both classical AND PQ alone each >= threshold (either/or)
//   pq_only:        PQ alone >= threshold (regardless of classical presence)
//   and_hybrid:     neither alone >= threshold, but combined >= threshold
//------------------------------------------------------------------------------
enum class authority_pq_class
{
   classical_only,
   mixed,
   pq_only,
   and_hybrid
};

struct authority_pq_classification
{
   authority_pq_class  pq_class;
   share_type          classical_weight;
   share_type          pq_weight;
   share_type          total_weight;
   bool                has_classical_keys;
   bool                has_pq_keys;
   bool                has_hybrid_keys;
};

// Classify an authority based on its key composition.
authority_pq_classification classify_authority( const graphene::protocol::authority& auth );

// Get PQ migration statistics across a set of authorities.
// Returns counts and total weight for each class, plus Gate G2 migrated value.
struct pq_migration_stats
{
   uint32_t   classical_only_count = 0;
   uint32_t   mixed_count = 0;
   uint32_t   pq_only_count = 0;
   uint32_t   and_hybrid_count = 0;

   share_type classical_only_value = 0;
   share_type mixed_value = 0;
   share_type pq_only_value = 0;
   share_type and_hybrid_value = 0;

   share_type total_value = 0;

   // Gate G2: only pq_only + and_hybrid value counts as migrated
   share_type gate_g2_migrated_value() const
   {
      return pq_only_value + and_hybrid_value;
   }
};

// Classify a single authority and return its classification.
authority_pq_classification classify_authority( const graphene::protocol::authority& auth );

// Compute migration statistics for a set of authorities.
pq_migration_stats get_pq_migration_stats( const std::vector<graphene::protocol::authority>& authorities );

} } // graphene::chain

FC_REFLECT( graphene::chain::pq_migration_stats,
   (classical_only_count)(mixed_count)(pq_only_count)(and_hybrid_count)
   (classical_only_value)(mixed_value)(pq_only_value)(and_hybrid_value)
   (total_value) )
