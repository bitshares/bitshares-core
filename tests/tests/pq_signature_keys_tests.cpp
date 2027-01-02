/*
 * BTS-PQ-1: PQ signature discovery for a signed transaction.
 *
 * ML-DSA has no public-key recovery, so a PQ signature only carries a key_ref
 * (key_id of an authority key). get_signature_keys_pq resolves key_ref back to
 * the pq_key_auths key. get_required_signatures_pq and
 * get_potential_signatures_pq mirror the classical API for ML-DSA keys.
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/pq_signature.hpp>

using namespace graphene::protocol;

namespace {

authority make_two_key_authority( pq_public_key_type& k1, pq_public_key_type& k2 )
{
   k1 = pq_public_key_type( 0, std::vector<char>( 2592, 0x11 ) );
   k2 = pq_public_key_type( 0, std::vector<char>( 2592, 0x22 ) );

   authority auth;
   auth.set_weight_threshold(2);
   auth.pq_key_auths.value[k1] = 1;
   auth.pq_key_auths.value[k2] = 1;
   return auth;
}

signed_transaction make_transaction()
{
   signed_transaction trx;
   account_update_operation op;
   op.account = account_id_type( 1 );
   trx.operations.push_back( op );
   return trx;
}

} // namespace

BOOST_AUTO_TEST_CASE( pq_potential_signatures_lists_all_authority_keys )
{
   pq_public_key_type k1, k2;
   authority auth = make_two_key_authority( k1, k2 );
   signed_transaction trx = make_transaction();

   auto get_active = [&]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner  = [&]( account_id_type ) -> const authority* { return &auth; };

   auto potential = trx.get_potential_signatures_pq( get_active, get_owner, false, false );
   BOOST_CHECK_EQUAL( potential.size(), 2u );
   BOOST_CHECK( potential.count( k1 ) == 1 );
   BOOST_CHECK( potential.count( k2 ) == 1 );
}

BOOST_AUTO_TEST_CASE( pq_required_signatures_respects_threshold )
{
   pq_public_key_type k1, k2;
   authority auth = make_two_key_authority( k1, k2 );
   signed_transaction trx = make_transaction();

   auto get_active = [&]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner  = [&]( account_id_type ) -> const authority* { return &auth; };

   flat_set<pq_public_key_type> one{ k1 };
   auto req_one = trx.get_required_signatures_pq( chain_id_type(), one, get_active, get_owner,
                                                  false, false );
   BOOST_CHECK_EQUAL( req_one.size(), 1u );
   BOOST_CHECK( req_one.count( k1 ) == 1 );

   flat_set<pq_public_key_type> both{ k1, k2 };
   auto req_both = trx.get_required_signatures_pq( chain_id_type(), both, get_active, get_owner,
                                                   false, false );
   BOOST_CHECK_EQUAL( req_both.size(), 2u );
}

BOOST_AUTO_TEST_CASE( pq_signature_keys_resolve_key_ref )
{
   pq_public_key_type k1, k2;
   authority auth = make_two_key_authority( k1, k2 );
   signed_transaction trx = make_transaction();

   trx.pq_signatures.value.push_back(
      pq_signature_type( 0, k2.key_id(), std::vector<char>( 4627, 0x33 ) ) );

   auto get_active = [&]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner  = [&]( account_id_type ) -> const authority* { return &auth; };

   auto keys = trx.get_signature_keys_pq( get_active, get_owner );
   BOOST_CHECK_EQUAL( keys.size(), 1u );
   BOOST_CHECK( keys.count( k2 ) == 1 );
   BOOST_CHECK( keys.count( k1 ) == 0 );
}

BOOST_AUTO_TEST_CASE( pq_signature_keys_ignore_unknown_key_ref )
{
   pq_public_key_type k1, k2;
   authority auth = make_two_key_authority( k1, k2 );
   signed_transaction trx = make_transaction();

   // key_ref that matches no required authority key.
   trx.pq_signatures.value.push_back(
      pq_signature_type( 0, fc::sha256::hash( "not-an-authority-key" ),
                         std::vector<char>( 4627, 0x44 ) ) );

   auto get_active = [&]( account_id_type ) -> const authority* { return &auth; };
   auto get_owner  = [&]( account_id_type ) -> const authority* { return &auth; };

   BOOST_CHECK_EQUAL( trx.get_signature_keys_pq( get_active, get_owner ).size(), 0u );
}
