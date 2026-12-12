/*
 * BTS-PQ-1 AX-R13: weight sums above 65535 must not wrap.
 *
 * weight_type stays uint16_t on purpose (one authority entry carries at most
 * 65535). The accumulators that add several entries must be 64-bit.
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/types.hpp>
#include <fc/crypto/elliptic.hpp>

using namespace graphene::protocol;

BOOST_AUTO_TEST_CASE( authority_with_weight_sum_above_65535_is_possible )
{
   fc::ecc::private_key k1 = fc::ecc::private_key::generate();
   fc::ecc::private_key k2 = fc::ecc::private_key::generate();
   fc::ecc::private_key k3 = fc::ecc::private_key::generate();

   authority auth( 131070, k1.get_public_key(), 65535, k2.get_public_key(), 65535 );
   BOOST_CHECK( !auth.is_impossible() );
   BOOST_CHECK_EQUAL( auth.weight_threshold(), 131070u );

   signed_transaction trx;
   account_update_operation op;
   op.account = account_id_type( 1 );
   trx.operations.push_back( op );

   auto get_active = [&]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner  = [&]( account_id_type ) -> const authority* { return &auth; };

   // One key does not satisfy the threshold, both do.
   flat_set<public_key_type> one_key{ k1.get_public_key() };
   auto req_one = trx.get_required_signatures( chain_id_type(), one_key, get_active, get_owner,
                                               false, false, 2 );
   BOOST_CHECK_EQUAL( req_one.size(), 1u );

   flat_set<public_key_type> two_keys{ k1.get_public_key(), k2.get_public_key() };
   auto req_two = trx.get_required_signatures( chain_id_type(), two_keys, get_active, get_owner,
                                               false, false, 2 );
   BOOST_CHECK_EQUAL( req_two.size(), 2u );

   // A third unrelated key is never selected.
   flat_set<public_key_type> all_keys{ k1.get_public_key(), k2.get_public_key(), k3.get_public_key() };
   auto req_all = trx.get_required_signatures( chain_id_type(), all_keys, get_active, get_owner,
                                               false, false, 2 );
   BOOST_CHECK_EQUAL( req_all.size(), 2u );
}
