#include <boost/test/unit_test.hpp>

#include <graphene/protocol/account.hpp>
#include <graphene/protocol/account_migrate_pq_operation.hpp>
#include <fc/crypto/elliptic.hpp>

#include <vector>

//------------------------------------------------------------------------------
// Task 2.6: Refuse and Migrate Address Authorities
//------------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE( account_with_address_authority_is_refused )
{
   // account_migrate_pq_operation without migrate_address_auths should reject
   // address authorities
   graphene::protocol::account_migrate_pq_operation op;
   op.account = graphene::protocol::account_id_type();

   graphene::protocol::authority auth;
   auth.weight_threshold = 1;
   // Add an address auth (not a key auth)
   auth.address_auths[ graphene::protocol::address() ] = 1;

   op.owner = auth;

   // validate() should throw because address_auths present without migrate_address_auths
   BOOST_CHECK_THROW( op.validate(), fc::exception );
}

BOOST_AUTO_TEST_CASE( address_migration_preserves_weight_threshold )
{
   // When migrate_address_auths=true, address auths should be migrated to key_auths
   graphene::protocol::account_migrate_pq_operation op;
   op.account = graphene::protocol::account_id_type();
   op.migrate_address_auths = true;

   graphene::protocol::authority auth;
   auth.weight_threshold = 50;
   // Add a key auth with weight 30
   auth.key_auths[ graphene::protocol::public_key_type() ] = 30;
   // Add an address auth with weight 20
   auth.address_auths[ graphene::protocol::address() ] = 20;

   op.owner = auth;

   // Should validate successfully (address auths allowed with migrate_address_auths=true)
   BOOST_CHECK_NO_THROW( op.validate() );

   // After migration simulation: address_auths cleared, key_auths should have
   // the address auth weight added to the existing key
   auto new_owner = *op.owner;
   BOOST_CHECK_EQUAL( new_owner.address_auths.size(), 0u );
   BOOST_CHECK_EQUAL( new_owner.key_auths.size(), 1u );
   // The key should have weight 30 + 20 = 50 (original key weight + address weight)
   BOOST_CHECK_EQUAL( new_owner.key_auths.begin()->second, 50 );
}

BOOST_AUTO_TEST_CASE( co_signer_still_required_after_migration )
{
   // After migration, the threshold should still require multiple keys
   graphene::protocol::account_migrate_pq_operation op;
   op.account = graphene::protocol::account_id_type();
   op.migrate_address_auths = true;

   graphene::protocol::authority auth;
   auth.weight_threshold = 100;
   auth.key_auths[ graphene::protocol::public_key_type() ] = 30;
   auth.address_auths[ graphene::protocol::address() ] = 20;

   op.owner = auth;

   BOOST_CHECK_NO_THROW( op.validate() );

   auto new_owner = *op.owner;
   BOOST_CHECK_EQUAL( new_owner.address_auths.size(), 0u );
   BOOST_CHECK_EQUAL( new_owner.key_auths.size(), 1u );
   // Key weight = 30 + 20 = 50, but threshold is 100, so still need co-signer
   BOOST_CHECK_EQUAL( new_owner.key_auths.begin()->second, 50 );
   BOOST_CHECK( new_owner.key_auths.begin()->second < new_owner.weight_threshold );
}
