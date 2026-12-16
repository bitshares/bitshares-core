#include <graphene/chain/pq_authority_classification.hpp>
#include <fc/exception/exception.hpp>

namespace graphene { namespace chain {

//------------------------------------------------------------------------------
// classify_authority
//
// Classifies an authority based on its key composition:
//   classical_only: only classical secp256k1 keys, no PQ keys
//   mixed:          both classical and PQ keys (separate, either/or)
//   pq_only:        only PQ keys, no classical keys
//   and_hybrid:     hybrid authority (both classical AND PQ required together)
//------------------------------------------------------------------------------
authority_pq_classification classify_authority( const graphene::protocol::authority& auth )
{
   authority_pq_classification result;
   result.classical_weight = 0;
   result.pq_weight = 0;
   result.total_weight = 0;
   result.has_classical_keys = false;
   result.has_pq_keys = false;
   result.has_hybrid_keys = false;

   // Count classical key weights
   for( const auto& ka : auth.key_auths )
   {
      result.classical_weight += ka.second;
      result.has_classical_keys = true;
   }

   // Count PQ key weights
   for( const auto& ka : auth.pq_key_auths.value )
   {
      result.pq_weight += ka.second;
      result.has_pq_keys = true;
   }

   result.total_weight = result.classical_weight + result.pq_weight;

   // Determine classification per BTS-PQ-1 spec:
   //   classical_only: classical alone >= threshold (no PQ keys or PQ irrelevant)
   //   mixed:          both classical AND PQ alone each >= threshold (either/or)
   //   pq_only:        PQ alone >= threshold (regardless of classical presence)
   //   and_hybrid:     neither alone >= threshold, but combined >= threshold
   //
   // Gate G2: pq_only + and_hybrid value counts as migrated.
   if( result.pq_weight >= auth.weight_threshold() )
   {
      // PQ alone can satisfy the threshold
      if( result.classical_weight >= auth.weight_threshold() )
         result.pq_class = authority_pq_class::mixed;   // both can satisfy independently
      else
         result.pq_class = authority_pq_class::pq_only; // only PQ can satisfy
   }
   else if( result.classical_weight >= auth.weight_threshold() )
   {
      // Only classical can satisfy the threshold
      result.pq_class = authority_pq_class::classical_only;
   }
   else if( result.total_weight >= auth.weight_threshold() )
   {
      // Neither alone, but combined they can satisfy
      result.pq_class = authority_pq_class::and_hybrid;
   }
   else
   {
      // Not enough weight at all - treat as classical_only (empty/insufficient authority)
      result.pq_class = authority_pq_class::classical_only;
   }

   return result;
}

//------------------------------------------------------------------------------
// get_pq_migration_stats
//
// Compute migration statistics across a set of authorities.
// Gate G2 counts only pq_only + and_hybrid value as migrated.
//------------------------------------------------------------------------------
pq_migration_stats get_pq_migration_stats( const std::vector<graphene::protocol::authority>& authorities )
{
   pq_migration_stats stats;

   for( const auto& auth : authorities )
   {
      auto classification = classify_authority( auth );

      switch( classification.pq_class )
      {
         case authority_pq_class::classical_only:
            stats.classical_only_count++;
            stats.classical_only_value += classification.total_weight;
            break;
         case authority_pq_class::mixed:
            stats.mixed_count++;
            stats.mixed_value += classification.total_weight;
            break;
         case authority_pq_class::pq_only:
            stats.pq_only_count++;
            stats.pq_only_value += classification.total_weight;
            break;
         case authority_pq_class::and_hybrid:
            stats.and_hybrid_count++;
            stats.and_hybrid_value += classification.total_weight;
            break;
      }

      stats.total_value += classification.total_weight;
   }

   return stats;
}

} } // graphene::chain
