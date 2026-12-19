#include <boost/test/unit_test.hpp>

#include <graphene/chain/pq_authority_classification.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_key.hpp>

#include <vector>
#include <iostream>
#include <string>

//------------------------------------------------------------------------------
// Task 2.5: Authority Classification and Gate G2 Metric
//------------------------------------------------------------------------------

namespace graphene { namespace chain {

inline std::ostream& operator<<( std::ostream& os, authority_pq_class c )
{
   switch( c )
   {
      case authority_pq_class::classical_only: return os << "classical_only";
      case authority_pq_class::mixed:          return os << "mixed";
      case authority_pq_class::pq_only:        return os << "pq_only";
      case authority_pq_class::and_hybrid:     return os << "and_hybrid";
   }
   return os << "unknown";
}

} } // graphene::chain

namespace fc {

template<typename T>
inline std::ostream& operator<<( std::ostream& os, const safe<T>& v )
{
   return os << v.value;
}

} // fc

BOOST_AUTO_TEST_CASE( all_mixed_chain_reports_zero_migrated )
{
   // Create a chain where all authorities are mixed (classical + PQ)
   std::vector<graphene::protocol::authority> authorities;

   // Authority with both classical and PQ keys
   graphene::protocol::authority auth1;
   auth1.set_weight_threshold(2);
   auth1.key_auths[ graphene::protocol::public_key_type() ] = 1;
   auth1.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 1;

   authorities.push_back( auth1 );

   auto stats = graphene::chain::get_pq_migration_stats( authorities );

   BOOST_CHECK_EQUAL( stats.mixed_count, 0 );
   BOOST_CHECK_EQUAL( stats.pq_only_count, 0 );
   BOOST_CHECK_EQUAL( stats.and_hybrid_count, 1 );
   BOOST_CHECK_EQUAL( stats.classical_only_count, 0 );

   // Gate G2 counts pq_only + and_hybrid → 2 (total weight of and_hybrid auth)
   BOOST_CHECK_EQUAL( stats.gate_g2_migrated_value(), 2 );
   BOOST_CHECK_EQUAL( stats.total_value, 2 );
}

BOOST_AUTO_TEST_CASE( classes_sum_to_total_value )
{
   std::vector<graphene::protocol::authority> authorities;

   // classical_only
   graphene::protocol::authority a1;
   a1.set_weight_threshold(10);
   a1.key_auths[ graphene::protocol::public_key_type() ] = 10;
   authorities.push_back( a1 );

   // mixed
   graphene::protocol::authority a2;
   a2.set_weight_threshold(20);
   a2.key_auths[ graphene::protocol::public_key_type() ] = 10;
   a2.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 10;
   authorities.push_back( a2 );

   // pq_only
   graphene::protocol::authority a3;
   a3.set_weight_threshold(30);
   a3.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 30;
   authorities.push_back( a3 );

   auto stats = graphene::chain::get_pq_migration_stats( authorities );

   BOOST_CHECK_EQUAL( stats.classical_only_count, 1 );
   BOOST_CHECK_EQUAL( stats.mixed_count, 0 );
   BOOST_CHECK_EQUAL( stats.pq_only_count, 1 );
   BOOST_CHECK_EQUAL( stats.and_hybrid_count, 1 );

   BOOST_CHECK_EQUAL( stats.classical_only_value, 10 );
   BOOST_CHECK_EQUAL( stats.mixed_value, 0 );
   BOOST_CHECK_EQUAL( stats.pq_only_value, 30 );
   BOOST_CHECK_EQUAL( stats.and_hybrid_value, 20 );

   BOOST_CHECK_EQUAL( stats.total_value, 60 );
   BOOST_CHECK_EQUAL( stats.classical_only_value + stats.mixed_value +
                      stats.pq_only_value + stats.and_hybrid_value, stats.total_value );
}

BOOST_AUTO_TEST_CASE( pq_only_and_and_hybrid_count_as_migrated )
{
   std::vector<graphene::protocol::authority> authorities;

   // pq_only authority
   graphene::protocol::authority pq_only;
   pq_only.set_weight_threshold(50);
   pq_only.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 50;
   authorities.push_back( pq_only );

   // and_hybrid authority
   graphene::protocol::authority and_hybrid;
   and_hybrid.set_weight_threshold(30);
   and_hybrid.key_auths[ graphene::protocol::public_key_type() ] = 10;
   and_hybrid.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 20;
   authorities.push_back( and_hybrid );

   auto stats = graphene::chain::get_pq_migration_stats( authorities );

   BOOST_CHECK_EQUAL( stats.pq_only_count, 1 );
   BOOST_CHECK_EQUAL( stats.and_hybrid_count, 1 );

   // Gate G2 counts only pq_only + and_hybrid
   BOOST_CHECK_EQUAL( stats.gate_g2_migrated_value(), 80 );
   BOOST_CHECK_EQUAL( stats.total_value, 80 );
}

BOOST_AUTO_TEST_CASE( address_auths_do_not_change_class )
{
   // Authority with address auths but no PQ keys should still be classical_only
   // (address auths are classical, not PQ)
   graphene::protocol::authority auth;
   auth.set_weight_threshold(10);
   auth.address_auths[ graphene::protocol::address() ] = 10;

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::classical_only );
   BOOST_CHECK( !classification.has_pq_keys );
   BOOST_CHECK( classification.has_classical_keys );
   BOOST_CHECK_EQUAL( classification.classical_weight, 10 );
}

BOOST_AUTO_TEST_CASE( classify_pq_only_authority )
{
   graphene::protocol::authority auth;
   auth.set_weight_threshold(10);
   auth.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 10;

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::pq_only );
   BOOST_CHECK( classification.has_pq_keys );
   BOOST_CHECK( !classification.has_classical_keys );
   BOOST_CHECK_EQUAL( classification.pq_weight, 10 );
   BOOST_CHECK_EQUAL( classification.total_weight, 10 );
}

BOOST_AUTO_TEST_CASE( classify_classical_only_authority )
{
   graphene::protocol::authority auth;
   auth.set_weight_threshold(10);
   auth.key_auths[ graphene::protocol::public_key_type() ] = 10;

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::classical_only );
   BOOST_CHECK( classification.has_classical_keys );
   BOOST_CHECK( !classification.has_pq_keys );
   BOOST_CHECK_EQUAL( classification.classical_weight, 10 );
   BOOST_CHECK_EQUAL( classification.total_weight, 10 );
}

// R9-022: Empty authority (no keys) must be classical_only, not pq_only,
// even when weight_threshold is 0 (pq_weight 0 >= threshold 0 would
// otherwise match the pq_only branch first).
BOOST_AUTO_TEST_CASE( classify_empty_authority_is_classical_only )
{
   graphene::protocol::authority auth;
   auth.set_weight_threshold( 0 );

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::classical_only );
   BOOST_CHECK( !classification.has_classical_keys );
   BOOST_CHECK( !classification.has_pq_keys );
   BOOST_CHECK_EQUAL( classification.pq_weight, 0 );
   BOOST_CHECK_EQUAL( classification.classical_weight, 0 );
   BOOST_CHECK_EQUAL( classification.total_weight, 0 );
}

// R9-022: Empty authority with non-zero threshold also classical_only.
BOOST_AUTO_TEST_CASE( classify_empty_authority_nonzero_threshold )
{
   graphene::protocol::authority auth;
   auth.set_weight_threshold( 10 );

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::classical_only );
   BOOST_CHECK( !classification.has_classical_keys );
   BOOST_CHECK( !classification.has_pq_keys );
   BOOST_CHECK_EQUAL( classification.total_weight, 0 );
}

// CLS-01: Impossible authority (total weight < threshold) should be mixed, not pq_only
BOOST_AUTO_TEST_CASE( impossible_authority_is_mixed_not_pq_only )
{
   // PQ weight 10, threshold 20 -> total 10 < 20, impossible
   graphene::protocol::authority auth;
   auth.set_weight_threshold( 20 );
   auth.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 10;

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::mixed );
   BOOST_CHECK( classification.has_pq_keys );
   BOOST_CHECK( !classification.has_classical_keys );
   BOOST_CHECK_EQUAL( classification.pq_weight, 10 );
   BOOST_CHECK_EQUAL( classification.total_weight, 10 );
}

// CLS-01: and_hybrid requires has_hybrid_keys (both classical and PQ keys)
BOOST_AUTO_TEST_CASE( and_hybrid_requires_hybrid_keys )
{
   // Authority with both classical and PQ keys, neither alone meets threshold
   // but combined they do -> should be and_hybrid
   graphene::protocol::authority auth;
   auth.set_weight_threshold( 30 );
   auth.key_auths[ graphene::protocol::public_key_type() ] = 10;
   auth.pq_key_auths.value[ graphene::protocol::pq_public_key_type() ] = 20;

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::and_hybrid );
   BOOST_CHECK( classification.has_classical_keys );
   BOOST_CHECK( classification.has_pq_keys );
   BOOST_CHECK( classification.has_hybrid_keys );
}

// CLS-01: Authority with only classical keys that doesn't meet threshold -> mixed (impossible)
BOOST_AUTO_TEST_CASE( impossible_classical_only_is_mixed )
{
   // Classical weight 10, threshold 20 -> total 10 < 20, impossible
   graphene::protocol::authority auth;
   auth.set_weight_threshold( 20 );
   auth.key_auths[ graphene::protocol::public_key_type() ] = 10;

   auto classification = graphene::chain::classify_authority( auth );
   BOOST_CHECK_EQUAL( classification.pq_class, graphene::chain::authority_pq_class::mixed );
   BOOST_CHECK( classification.has_classical_keys );
   BOOST_CHECK( !classification.has_pq_keys );
   BOOST_CHECK_EQUAL( classification.classical_weight, 10 );
   BOOST_CHECK_EQUAL( classification.total_weight, 10 );
}
