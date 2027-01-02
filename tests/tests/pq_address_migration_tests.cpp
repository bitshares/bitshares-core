#include <boost/test/unit_test.hpp>

#include <graphene/protocol/account.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/global_property_object.hpp>
// registry_object.hpp uses tag<by_account> but does not forward-declare it;
// witness_object.hpp provides the forward declaration needed for standalone compilation.
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/registry_object.hpp>
#include <fc/crypto/elliptic.hpp>

#include "../common/database_fixture.hpp"

#include <vector>

using namespace graphene::protocol;
using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

pq_public_key_type make_ml_dsa87_key( uint8_t fill )
{
   return pq_public_key_type(
      0, std::vector<char>( fc::ML_DSA_87_PUBLIC_KEY_SIZE, static_cast<char>( fill ) ) );
}

pq_kem_key_type make_ml_kem1024_key( uint8_t fill )
{
   return pq_kem_key_type(
      std::vector<char>( fc::ML_KEM_1024_ENCAP_KEY_SIZE, static_cast<char>( fill ) ) );
}

void sign_trx( database_fixture& fixture, signed_transaction& trx,
               const std::vector<fc::ecc::private_key>& keys )
{
   set_expiration( fixture.db, trx );
   for( const auto& key : keys )
      fixture.sign( trx, key );
}

void activate_pq_serialization( database& db )
{
   db.modify( db.get_global_properties(), []( global_property_object& p )
   {
      p.parameters.extensions.value.pq_serialization_active = true;
   });
}

} // namespace

BOOST_AUTO_TEST_SUITE( pq_address_migration_tests )

//------------------------------------------------------------------------------
// Task 2.6 / F2: protocol validation refuses address authorities unless the
// migration flag is supplied. Use a non-default account id so the rejection is
// caused by the address-authority rule, not the account-id guard.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_with_address_authority_is_refused )
{
   account_migrate_pq_operation op;
   op.account = account_id_type( 1 );
   op.fee = asset( 0 );

   authority auth;
   auth.set_weight_threshold( 1 );
   auth.address_auths[ address() ] = 1;
   op.owner = auth;

   BOOST_CHECK_THROW( op.validate(), fc::exception );

   authority classical;
   classical.set_weight_threshold( 1 );
   classical.add_authority( public_key_type(), 1 );
   op.owner = classical;
   BOOST_CHECK_NO_THROW( op.validate() );
}

//------------------------------------------------------------------------------
// F2: positional per-address weight conservation. Two address authorities are
// replaced one-for-one into pq_key_auths with their original positional
// weights; address_auths is cleared and no classical key_auths are synthesized.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( address_migration_preserves_positional_address_weights )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-addr-alice" );
   auto bob_key   = fixture.generate_private_key( "g4-addr-bob" );
   auto alice_pub = alice_key.get_public_key();
   auto bob_pub   = bob_key.get_public_key();

   const account_object& acct = fixture.create_account( "g4-addr-owner", alice_pub );
   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 30 );
      a.owner.address_auths[ address( alice_pub ) ] = 10;
      a.owner.address_auths[ address( bob_pub ) ] = 20;
   } );

   const authority current_owner = db.get<account_object>( acct.id ).owner;
   BOOST_REQUIRE_EQUAL( current_owner.address_auths.size(), 2u );

   std::vector<weight_type> weights;
   for( const auto& entry : current_owner.address_auths )
      weights.push_back( entry.second );
   BOOST_REQUIRE_EQUAL( weights.size(), 2u );

   const pq_public_key_type key1 = make_ml_dsa87_key( 0x11 );
   const pq_public_key_type key2 = make_ml_dsa87_key( 0x22 );

   account_migrate_pq_operation op;
   op.fee = asset( 0 );
   op.account = acct.id;
   op.owner = current_owner;
   op.migrate_address_auths = true;
   op.address_keys.push_back( { key1, weights[0] } );
   op.address_keys.push_back( { key2, weights[1] } );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   sign_trx( fixture, trx, { alice_key, bob_key } );
   PUSH_TX( db, trx, ~0 );

   const account_object& updated = db.get<account_object>( acct.id );
   BOOST_CHECK_EQUAL( updated.owner.address_auths.size(), 0u );
   BOOST_CHECK_EQUAL( updated.owner.pq_key_auths.value.size(), 2u );
   BOOST_CHECK_EQUAL( updated.owner.pq_key_auths.value.at( key1 ), weights[0] );
   BOOST_CHECK_EQUAL( updated.owner.pq_key_auths.value.at( key2 ), weights[1] );
   BOOST_CHECK_EQUAL( updated.owner.key_auths.size(), 0u );
   BOOST_CHECK_EQUAL( updated.owner.weight_threshold, 30u );
}

//------------------------------------------------------------------------------
// F2: reject aggregate-only conservation errors, count mismatches, duplicate
// replacements, zero weights, and non-approved or malformed replacement keys.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( address_migration_rejects_conservation_violations )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-reject-alice" );
   auto bob_key   = fixture.generate_private_key( "g4-reject-bob" );
   auto alice_pub = alice_key.get_public_key();
   auto bob_pub   = bob_key.get_public_key();

   const account_object& acct = fixture.create_account( "g4-reject-owner", alice_pub );
   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 30 );
      a.owner.address_auths[ address( alice_pub ) ] = 10;
      a.owner.address_auths[ address( bob_pub ) ] = 20;
   } );

   const authority current_owner = db.get<account_object>( acct.id ).owner;
   BOOST_REQUIRE_EQUAL( current_owner.address_auths.size(), 2u );

   std::vector<weight_type> weights;
   for( const auto& entry : current_owner.address_auths )
      weights.push_back( entry.second );

   const pq_public_key_type key1 = make_ml_dsa87_key( 0x31 );
   const pq_public_key_type key2 = make_ml_dsa87_key( 0x32 );

   auto expect_reject = [&]( account_migrate_pq_operation bad )
   {
      signed_transaction trx;
      trx.operations.push_back( bad );
      trx.validate();
      sign_trx( fixture, trx, { alice_key, bob_key } );
      BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
   };

   auto base_op = [&]()
   {
      account_migrate_pq_operation op;
      op.fee = asset( 0 );
      op.account = acct.id;
      op.owner = current_owner;
      op.migrate_address_auths = true;
      op.address_keys.push_back( { key1, weights[0] } );
      op.address_keys.push_back( { key2, weights[1] } );
      return op;
   };

   // Positional weight swap: aggregate sum is unchanged (30), positions wrong.
   {
      auto bad = base_op();
      bad.address_keys.clear();
      bad.address_keys.push_back( { key1, weights[1] } );
      bad.address_keys.push_back( { key2, weights[0] } );
      expect_reject( bad );
   }

   // Replacement count mismatch.
   {
      auto bad = base_op();
      bad.address_keys.pop_back();
      expect_reject( bad );
   }

   // Duplicate replacement keys.
   {
      auto bad = base_op();
      bad.address_keys.clear();
      bad.address_keys.push_back( { key1, weights[0] } );
      bad.address_keys.push_back( { key1, weights[1] } );
      expect_reject( bad );
   }

   // Zero-weight replacement.
   {
      auto bad = base_op();
      bad.address_keys[0].second = 0;
      expect_reject( bad );
   }

   // Non-approved/unimplemented tag.
   {
      auto bad = base_op();
      bad.address_keys[0].first =
         pq_public_key_type( 2, std::vector<char>( 33, 0x03 ) );
      expect_reject( bad );
   }

   // Wrong key length even for tag 0.
   {
      auto bad = base_op();
      bad.address_keys[0].first =
         pq_public_key_type( 0, std::vector<char>( fc::ML_DSA_87_PUBLIC_KEY_SIZE - 1, 0x44 ) );
      expect_reject( bad );
   }

   // Every failed attempt must leave the current authority untouched.
   BOOST_CHECK( db.get<account_object>( acct.id ).owner == current_owner );
}

//------------------------------------------------------------------------------
// F2: existing account co-signers, classical key_auths, and PQ key_auths are
// preserved when the supplied slot leaves them empty. Address auths are
// replaced positionally into pq_key_auths.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( address_migration_preserves_cosigners_and_key_sets )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-preserve-alice" );
   auto cosigner_key = fixture.generate_private_key( "g4-preserve-cosigner" );
   auto alice_pub = alice_key.get_public_key();
   auto cosigner_pub = cosigner_key.get_public_key();
   auto classical_pub = fixture.generate_private_key( "g4-preserve-classical" ).get_public_key();

   const account_object& acct = fixture.create_account( "g4-preserve-owner", alice_pub );
   const account_object& cosigner = fixture.create_account( "g4-preserve-cosigner", cosigner_pub );

   const pq_public_key_type existing_pq = make_ml_dsa87_key( 0x41 );
   const pq_public_key_type new_pq = make_ml_dsa87_key( 0x42 );

   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 10 );
      a.owner.account_auths[ account_id_type( cosigner.id ) ] = 10;
      a.owner.key_auths[ classical_pub ] = 3;
      a.owner.pq_key_auths.value[ existing_pq ] = 2;
      a.owner.address_auths[ address( alice_pub ) ] = 5;
   } );

   authority supplied;
   supplied.set_weight_threshold( 10 );
   supplied.account_auths[ account_id_type( cosigner.id ) ] = 10;

   account_migrate_pq_operation op;
   op.fee = asset( 0 );
   op.account = acct.id;
   op.owner = supplied;
   op.migrate_address_auths = true;
   op.address_keys.push_back( { new_pq, 5 } );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   sign_trx( fixture, trx, { cosigner_key } );
   PUSH_TX( db, trx, ~0 );

   const authority& updated = db.get<account_object>( acct.id ).owner;
   BOOST_CHECK_EQUAL( updated.address_auths.size(), 0u );
   BOOST_CHECK_EQUAL( updated.account_auths.size(), 1u );
   BOOST_CHECK_EQUAL( updated.account_auths.at( account_id_type( cosigner.id ) ), 10u );
   BOOST_CHECK_EQUAL( updated.key_auths.size(), 1u );
   BOOST_CHECK_EQUAL( updated.key_auths.at( classical_pub ), 3u );
   BOOST_CHECK_EQUAL( updated.pq_key_auths.value.size(), 2u );
   BOOST_CHECK_EQUAL( updated.pq_key_auths.value.at( existing_pq ), 2u );
   BOOST_CHECK_EQUAL( updated.pq_key_auths.value.at( new_pq ), 5u );
   BOOST_CHECK_EQUAL( updated.weight_threshold, 10u );
}

//------------------------------------------------------------------------------
// F2: a conflicting weight for an existing account co-signer is rejected.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( address_migration_rejects_conflicting_cosigner_weight )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-conflict-alice" );
   auto cosigner_key = fixture.generate_private_key( "g4-conflict-cosigner" );
   auto alice_pub = alice_key.get_public_key();
   auto cosigner_pub = cosigner_key.get_public_key();

   const account_object& acct = fixture.create_account( "g4-conflict-owner", alice_pub );
   const account_object& cosigner = fixture.create_account( "g4-conflict-cosigner", cosigner_pub );

   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 10 );
      a.owner.account_auths[ account_id_type( cosigner.id ) ] = 10;
      a.owner.address_auths[ address( alice_pub ) ] = 5;
   } );

   authority supplied;
   supplied.set_weight_threshold( 10 );
   supplied.account_auths[ account_id_type( cosigner.id ) ] = 5;
   // Echo an address weight so protocol validation sees a non-impossible
   // supplied authority; the evaluator must still reject the co-signer change.
   supplied.address_auths[ address( alice_pub ) ] = 5;

   account_migrate_pq_operation op;
   op.fee = asset( 0 );
   op.account = acct.id;
   op.owner = supplied;
   op.migrate_address_auths = true;
   op.address_keys.push_back( { make_ml_dsa87_key( 0x43 ), 5 } );

   const authority before = db.get<account_object>( acct.id ).owner;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   sign_trx( fixture, trx, { cosigner_key } );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );

   BOOST_CHECK( db.get<account_object>( acct.id ).owner == before );
}

//------------------------------------------------------------------------------
// BLOCKER-6: account_migrate_pq must validate weight threshold against CURRENT
// account state, not the proposed new authority. Migration with a threshold
// that does not match the current authority must be rejected.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( account_migrate_pq_rejects_threshold_mismatch_current_state )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-thresh-mismatch-alice" );
   auto alice_pub = alice_key.get_public_key();

   const account_object& acct = fixture.create_account( "g4-thresh-mismatch-owner", alice_pub );

   // Current authority has threshold 10
   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 10 );
      a.owner.key_auths[ alice_pub ] = 10;
   } );

   // Try to migrate with threshold 20 (does not match current state)
   authority supplied;
   supplied.set_weight_threshold( 20 );
   supplied.key_auths[ alice_pub ] = 20;

   account_migrate_pq_operation op;
   op.fee = asset( 0 );
   op.account = acct.id;
   op.owner = supplied;

   const authority before = db.get<account_object>( acct.id ).owner;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   sign_trx( fixture, trx, { alice_key } );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );

   BOOST_CHECK( db.get<account_object>( acct.id ).owner == before );
}

//------------------------------------------------------------------------------
// F2 explicit replacement: a non-empty supplied key set replaces that set, and
// the final authority must still satisfy its threshold.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( address_migration_applies_explicit_key_set_replacement )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-replace-alice" );
   auto cosigner_key = fixture.generate_private_key( "g4-replace-cosigner" );
   auto alice_pub = alice_key.get_public_key();
   auto cosigner_pub = cosigner_key.get_public_key();
   auto old_classical = fixture.generate_private_key( "g4-replace-old" ).get_public_key();
   auto new_classical = fixture.generate_private_key( "g4-replace-new" ).get_public_key();

   const account_object& acct = fixture.create_account( "g4-replace-owner", alice_pub );
   const account_object& cosigner = fixture.create_account( "g4-replace-cosigner", cosigner_pub );

   const pq_public_key_type existing_pq = make_ml_dsa87_key( 0x51 );
   const pq_public_key_type supplied_pq = make_ml_dsa87_key( 0x52 );
   const pq_public_key_type replacement_pq = make_ml_dsa87_key( 0x53 );

   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 10 );
      a.owner.account_auths[ account_id_type( cosigner.id ) ] = 10;
      a.owner.key_auths[ old_classical ] = 4;
      a.owner.pq_key_auths.value[ existing_pq ] = 2;
      a.owner.address_auths[ address( alice_pub ) ] = 5;
   } );

   authority supplied;
   supplied.set_weight_threshold( 10 );
   supplied.account_auths[ account_id_type( cosigner.id ) ] = 10;
   supplied.key_auths[ new_classical ] = 2;
   supplied.pq_key_auths.value[ supplied_pq ] = 1;

   account_migrate_pq_operation op;
   op.fee = asset( 0 );
   op.account = acct.id;
   op.owner = supplied;
   op.migrate_address_auths = true;
   op.address_keys.push_back( { replacement_pq, 5 } );

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   sign_trx( fixture, trx, { cosigner_key } );
   PUSH_TX( db, trx, ~0 );

   const authority& updated = db.get<account_object>( acct.id ).owner;
   BOOST_CHECK_EQUAL( updated.address_auths.size(), 0u );
   BOOST_CHECK_EQUAL( updated.key_auths.size(), 1u );
   BOOST_CHECK( updated.key_auths.find( new_classical ) != updated.key_auths.end() );
   BOOST_CHECK( updated.key_auths.find( old_classical ) == updated.key_auths.end() );
   BOOST_CHECK_EQUAL( updated.pq_key_auths.value.size(), 2u );
   BOOST_CHECK( updated.pq_key_auths.value.find( existing_pq ) == updated.pq_key_auths.value.end() );
   BOOST_CHECK_EQUAL( updated.pq_key_auths.value.at( supplied_pq ), 1u );
   BOOST_CHECK_EQUAL( updated.pq_key_auths.value.at( replacement_pq ), 5u );
}

//------------------------------------------------------------------------------
// F2: final authority impossibility is checked after resolution against
// current state, not merely on the supplied slot.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( address_migration_rejects_final_impossible_authority )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto alice_key = fixture.generate_private_key( "g4-impossible-alice" );
   auto bob_key = fixture.generate_private_key( "g4-impossible-bob" );
   auto alice_pub = alice_key.get_public_key();
   auto bob_pub = bob_key.get_public_key();
   auto weak_pub = fixture.generate_private_key( "g4-impossible-weak" ).get_public_key();

   const account_object& acct = fixture.create_account( "g4-impossible-owner", alice_pub );
   db.modify( acct, [&]( account_object& a )
   {
      a.owner.clear();
      a.owner.set_weight_threshold( 100 );
      a.owner.address_auths[ address( alice_pub ) ] = 40;
      a.owner.key_auths[ bob_pub ] = 60;
   } );

   // Supplied slot is non-impossible on its own (10 + 90 = 100), but its
   // echoed address weight is discarded and the replacement key set only
   // leaves 10 + 40 after resolution.
   authority supplied;
   supplied.set_weight_threshold( 100 );
   supplied.key_auths[ weak_pub ] = 10;
   supplied.address_auths[ address( alice_pub ) ] = 90;

   account_migrate_pq_operation op;
   op.fee = asset( 0 );
   op.account = acct.id;
   op.owner = supplied;
   op.migrate_address_auths = true;
   op.address_keys.push_back( { make_ml_dsa87_key( 0x61 ), 40 } );

   const authority before = db.get<account_object>( acct.id ).owner;

   signed_transaction trx;
   trx.operations.push_back( op );
   trx.validate();
   sign_trx( fixture, trx, { alice_key, bob_key } );
   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );

   BOOST_CHECK( db.get<account_object>( acct.id ).owner == before );
}

//------------------------------------------------------------------------------
// F2 / BLOCKER-10: pq_memo_key cannot be set or rotated via account_update
// (even by owner), and memo migration requires owner authority rather than
// active authority.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( memo_custody_requires_owner_authority )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto owner_key = fixture.generate_private_key( "g4-memo-owner" );
   auto active_key = fixture.generate_private_key( "g4-memo-active" );
   auto owner_pub = owner_key.get_public_key();
   auto active_pub = active_key.get_public_key();

   const account_object& acct = fixture.create_account( "g4-memo-account", owner_pub );
   db.modify( acct, [&]( account_object& a )
   {
      a.active.clear();
      a.active.set_weight_threshold( 1 );
      a.active.add_authority( active_pub, 1 );
   } );

   const pq_kem_key_type kem_key = make_ml_kem1024_key( 0x71 );
   const pq_kem_key_type kem_key2 = make_ml_kem1024_key( 0x72 );

   auto registry_index_of = [&]() -> const registry_index&
   {
      return db.get_index_type< registry_index >();
   };

   // account_update must reject setting pq_memo_key under active authority.
   {
      account_update_operation upd;
      upd.fee = asset( 0 );
      upd.account = acct.id;
      account_options opts = db.get<account_object>( acct.id ).options;
      opts.pq_memo_key.value = kem_key;
      upd.new_options = opts;

      signed_transaction trx;
      trx.operations.push_back( upd );
      trx.validate();
      sign_trx( fixture, trx, { active_key } );
      BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
   }

   // account_update must also reject setting pq_memo_key under owner authority.
   {
      account_update_operation upd;
      upd.fee = asset( 0 );
      upd.account = acct.id;
      account_options opts = db.get<account_object>( acct.id ).options;
      opts.pq_memo_key.value = kem_key;
      upd.new_options = opts;

      signed_transaction trx;
      trx.operations.push_back( upd );
      trx.validate();
      sign_trx( fixture, trx, { owner_key } );
      BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
   }

   // Memo migration signed only by active authority is rejected.
   {
      account_migrate_pq_operation mig;
      mig.fee = asset( 0 );
      mig.account = acct.id;
      mig.new_memo_key = kem_key;

      signed_transaction trx;
      trx.operations.push_back( mig );
      trx.validate();
      sign_trx( fixture, trx, { active_key } );
      BOOST_CHECK_THROW( PUSH_TX( db, trx ), fc::exception );
   }

   BOOST_CHECK( !db.get<account_object>( acct.id ).options.pq_memo_key.value.valid() );
   {
      const auto& idx = registry_index_of().indices().get< by_account >();
      BOOST_CHECK( idx.find( account_id_type( acct.id ) ) == idx.end() );
   }

   // Memo migration signed by owner authority succeeds and updates the
   // registry atomically with the account memo key.
   {
      account_migrate_pq_operation mig;
      mig.fee = asset( 0 );
      mig.account = acct.id;
      mig.new_memo_key = kem_key;

      signed_transaction trx;
      trx.operations.push_back( mig );
      trx.validate();
      sign_trx( fixture, trx, { owner_key } );
      PUSH_TX( db, trx );
   }

   BOOST_REQUIRE( db.get<account_object>( acct.id ).options.pq_memo_key.value.valid() );
   BOOST_CHECK( *db.get<account_object>( acct.id ).options.pq_memo_key.value == kem_key );
   {
      const auto& idx = registry_index_of().indices().get< by_account >();
      auto itr = idx.find( account_id_type( acct.id ) );
      BOOST_REQUIRE( itr != idx.end() );
      BOOST_CHECK( itr->pq_memo_key == kem_key.data() );
   }

   // Rotating pq_memo_key via account_update remains forbidden even with both
   // owner and active signatures.
   {
      account_update_operation upd;
      upd.fee = asset( 0 );
      upd.account = acct.id;
      account_options opts = db.get<account_object>( acct.id ).options;
      opts.pq_memo_key.value = kem_key2;
      upd.new_options = opts;

      signed_transaction trx;
      trx.operations.push_back( upd );
      trx.validate();
      sign_trx( fixture, trx, { owner_key, active_key } );
      BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );
   }

   BOOST_CHECK( *db.get<account_object>( acct.id ).options.pq_memo_key.value == kem_key );
}

//------------------------------------------------------------------------------
// GOV-15 / F2 atomicity: with_transaction rewinds an authority swap and a
// registry upsert together when a failure is injected after both writes.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( gov15_atomic_rollback_on_injected_failure )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto key = fixture.generate_private_key( "g4-atomic" );
   const account_object& acct = fixture.create_account( "g4-atomic-account", key.get_public_key() );
   const authority original_owner = acct.owner;
   const pq_kem_key_type kem_key = make_ml_kem1024_key( 0x81 );

   authority new_owner;
   new_owner.set_weight_threshold( 1 );
   new_owner.add_authority( make_ml_dsa87_key( 0x82 ), 1 );

   BOOST_CHECK_THROW(
      db.with_transaction( [&]() -> void_result
      {
         db.modify( acct, [&]( account_object& a )
         {
            a.owner = new_owner;
            a.options.pq_memo_key.value = kem_key;
         } );
         db.create< registry_object >( [&]( registry_object& r )
         {
            r.account = acct.id;
            r.pq_memo_key = kem_key.data();
            r.fingerprint = "deadbeef";
            r.witness_quorum = {};
         } );
         FC_THROW_EXCEPTION( fc::exception, "injected failure during migration" );
         return void_result();
      } ),
      fc::exception );

   const account_object& after = db.get<account_object>( acct.id );
   BOOST_CHECK( after.owner == original_owner );
   BOOST_CHECK( !after.options.pq_memo_key.value.valid() );
   const auto& idx = db.get_index_type< graphene::chain::registry_index >().indices().get< by_account >();
   BOOST_CHECK( idx.find( account_id_type( acct.id ) ) == idx.end() );
}

//------------------------------------------------------------------------------
// GOV-15 / F2 atomicity: push a real account_migrate_pq through the evaluator,
// then fail a second operation in the same transaction. The authority swap,
// memo key, and registry object must all roll back.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( gov15_real_migration_rolled_back_on_transaction_failure )
{
   database_fixture fixture;
   auto& db = fixture.db;
   activate_pq_serialization( db );

   auto key = fixture.generate_private_key( "g4-real-rollback" );
   const account_object& acct = fixture.create_account( "g4-real-rollback", key.get_public_key() );
   const authority original_owner = acct.owner;
   const pq_kem_key_type kem_key = make_ml_kem1024_key( 0x91 );

   // Activate serialization so the tag-80 operation reaches its explicit
   // rejection and the migration path's post-activation checks apply.
   db.modify( db.get_global_properties(), []( global_property_object& p )
   {
      p.parameters.extensions.value.pq_serialization_active = true;
   } );

   account_migrate_pq_operation mig;
   mig.fee = asset( 0 );
   mig.account = acct.id;
   mig.owner = authority();
   mig.owner->set_weight_threshold( 1 );
   mig.owner->add_authority( make_ml_dsa87_key( 0x92 ), 1 );
   mig.new_memo_key = kem_key;

   recovery_commitment_operation recovery;
   recovery.fee = asset( 1000 );
   recovery.account = acct.id;
   recovery.commitment = fc::sha256::hash( "g4-recovery-injection" );
   recovery.expiration = db.head_block_time() + fc::days( 1 );

   signed_transaction trx;
   trx.operations.push_back( mig );
   trx.operations.push_back( recovery );
   trx.validate();
   sign_trx( fixture, trx, { key } );

   BOOST_CHECK_THROW( PUSH_TX( db, trx, ~0 ), fc::exception );

   const account_object& after = db.get<account_object>( acct.id );
   BOOST_CHECK( after.owner == original_owner );
   BOOST_CHECK( !after.options.pq_memo_key.value.valid() );
   const auto& idx = db.get_index_type< graphene::chain::registry_index >().indices().get< by_account >();
   BOOST_CHECK( idx.find( account_id_type( acct.id ) ) == idx.end() );
}

BOOST_AUTO_TEST_SUITE_END()
