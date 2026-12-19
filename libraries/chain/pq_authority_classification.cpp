#include <graphene/chain/pq_authority_classification.hpp>
#include <fc/exception/exception.hpp>

namespace graphene { namespace chain {

//------------------------------------------------------------------------------
// classify_authority
//
// Classifies an authority based on its key composition per A3 §4.12:
//   classical_only: only classical keys (secp256k1 + account + address), no PQ keys
//   pq_only:        PQ alone >= threshold AND has actual PQ keys, OR only PQ keys exist
//   and_hybrid:     neither alone >= threshold, but combined >= threshold AND has hybrid keys
//   mixed:          everything else (including impossible authorities)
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

   // Count classical key weights (secp256k1 keys)
   for( const auto& ka : auth.key_auths )
   {
      result.classical_weight += ka.second;
      result.has_classical_keys = true;
   }

   // Count account authority weights (account references)
   for( const auto& aa : auth.account_auths )
   {
      result.classical_weight += aa.second;
      result.has_classical_keys = true;
   }

   // Count address authority weights (address references)
   for( const auto& ad : auth.address_auths )
   {
      result.classical_weight += ad.second;
      result.has_classical_keys = true;
   }

   // Count PQ key weights (ML-DSA-87, SLH-DSA, etc.)
   for( const auto& ka : auth.pq_key_auths.value )
   {
      result.pq_weight += ka.second;
      result.has_pq_keys = true;
   }

   result.total_weight = result.classical_weight + result.pq_weight;

   // Check if authority is impossible (total weight < threshold)
   bool is_impossible = (result.total_weight < auth.weight_threshold);

   // has_hybrid_keys: true if authority has BOTH classical AND PQ keys
   // This is used to validate and_hybrid classification per A3 §4.12
   result.has_hybrid_keys = result.has_classical_keys && result.has_pq_keys;

   // Determine classification per A3 §4.12:
   //   pq_only:     PQ alone >= threshold AND has actual PQ keys, OR only PQ keys exist
   //   classical_only: classical alone >= threshold and no PQ keys
   //   and_hybrid:     neither alone >= threshold, combined >= threshold, AND has hybrid keys
   //   mixed:          everything else (including impossible authorities)
   //
   // Empty authority (no keys at all) -> classical_only
   // Must be checked first so threshold-0 empty authority is not misclassified as pq_only.
   if( !result.has_classical_keys && !result.has_pq_keys )
   {
      result.pq_class = authority_pq_class::classical_only;
   }
   // Impossible authorities (total weight < threshold) -> mixed, not migrated
   else if( is_impossible )
   {
      result.pq_class = authority_pq_class::mixed;
   }
   // PQ alone can satisfy threshold AND has actual PQ keys -> pq_only
   else if( result.has_pq_keys && result.pq_weight >= auth.weight_threshold )
   {
      result.pq_class = authority_pq_class::pq_only;
   }
   // Only PQ keys exist (but PQ doesn't reach threshold) -> pq_only
   else if( result.has_pq_keys && !result.has_classical_keys )
   {
      result.pq_class = authority_pq_class::pq_only;
   }
   // Classical alone can satisfy threshold AND no PQ keys -> classical_only
   else if( result.classical_weight >= auth.weight_threshold && !result.has_pq_keys )
   {
      result.pq_class = authority_pq_class::classical_only;
   }
   // Neither alone, but combined they can satisfy -> and_hybrid
   // A3 §4.12: and_hybrid requires at least one hybrid key (tag 3)
   else if( result.classical_weight < auth.weight_threshold &&
            result.pq_weight < auth.weight_threshold &&
            result.total_weight >= auth.weight_threshold &&
            result.has_hybrid_keys )
   {
      result.pq_class = authority_pq_class::and_hybrid;
   }
   else
   {
      // Everything else -> mixed (including impossible authorities already handled above)
      result.pq_class = authority_pq_class::mixed;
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
