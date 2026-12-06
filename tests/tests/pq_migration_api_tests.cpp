/*
 * Copyright (c) 2026 BitShares contributors.
 *
 * The MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */


// Migration KPIs (plan section 8.5) and feed producer readiness (plan section 8.6)

#include <boost/test/unit_test.hpp>

#include <graphene/app/database_api.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/protocol/pq.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   struct pq_migration_fixture : database_fixture
   {
      const fc::pq::private_key lattice_key =
            fc::pq::private_key::from_seed( fc::pq::scheme::ml_dsa_65, fc::sha256::hash( std::string( "kpi-l" ) ) );
      const fc::pq::private_key hash_key =
            fc::pq::private_key::from_seed( fc::pq::scheme::slh_dsa_sha2_128f, fc::sha256::hash( std::string( "kpi-h" ) ) );

      authority dual() const
      {
         return authority( 2, pq_commitment_key( lattice_key.get_public_key() ), 1,
                              pq_commitment_key( hash_key.get_public_key() ), 1 );
      }

      void set_authorities( account_id_type acct, const fc::ecc::private_key& key, const authority& owner,
                            const authority& active )
      {
         account_update_operation op;
         op.account = acct;
         op.owner = owner;
         op.active = active;
         signed_transaction trx;
         trx.operations.push_back( op );
         set_expiration( db, trx );
         sign( trx, key );
         PUSH_TX( db, trx );
      }

      graphene::app::pq_migration_stats all_stats( graphene::app::database_api& api, uint32_t page )
      {
         graphene::app::pq_migration_stats sum;
         optional<account_id_type> start;
         do
         {
            const auto s = api.get_pq_migration_stats( page, start );
            BOOST_CHECK_LE( s.accounts, page );
            sum.accounts += s.accounts;
            sum.migrated += s.migrated;
            sum.dual_family += s.dual_family;
            sum.with_recovery += s.with_recovery;
            sum.stake += s.stake;
            sum.stake_migrated += s.stake_migrated;
            start = s.next_start_id;
         } while( start.valid() );
         return sum;
      }
   };

} // anonymous namespace

BOOST_FIXTURE_TEST_SUITE( pq_migration_api_tests, pq_migration_fixture )

BOOST_AUTO_TEST_CASE( migration_stats )
{ try {
   ACTORS( (alice)(bob)(carol) )
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer( committee_account, bob_id, asset( 500000 ) );
   generate_block();

   graphene::app::application_options opt;
   opt.api_limit_get_pq_migration_stats = 50;
   graphene::app::database_api api( db, &opt );

   const auto before = api.get_pq_migration_stats();
   BOOST_CHECK( !before.next_start_id.valid() );
   const uint32_t all_accounts = db.get_index_type<account_index>().indices().size();
   BOOST_CHECK_EQUAL( before.accounts, all_accounts );

   // alice: dual-family owner and active, migrated
   set_authorities( alice_id, alice_private_key, dual(), dual() );
   // bob: dual-family owner, but an active authority that ECDSA alone satisfies: not migrated
   set_authorities( bob_id, bob_private_key, dual(),
                    authority( 1, public_key_type( bob_private_key.get_public_key() ), 1,
                                  pq_commitment_key( lattice_key.get_public_key() ), 1 ) );
   // carol: an account authority on alice, who has migrated, and a PQ key: migrated, not dual-family
   authority via_alice( 1, pq_commitment_key( lattice_key.get_public_key() ), 1 );
   via_alice.account_auths[ alice_id ] = 1;
   set_authorities( carol_id, carol_private_key, via_alice, via_alice );
   generate_block();

   const auto after = api.get_pq_migration_stats();
   BOOST_CHECK_EQUAL( after.accounts, all_accounts );
   BOOST_CHECK_EQUAL( after.migrated, before.migrated + 2 );
   BOOST_CHECK_EQUAL( after.dual_family, before.dual_family + 1 );
   const share_type alice_stake = get_balance( alice_id, asset_id_type() );
   const share_type carol_stake = get_balance( carol_id, asset_id_type() );
   BOOST_CHECK( after.stake_migrated == before.stake_migrated + alice_stake + carol_stake );

   // pages add up to the same counts
   const auto paged = all_stats( api, 3 );
   BOOST_CHECK_EQUAL( paged.accounts, after.accounts );
   BOOST_CHECK_EQUAL( paged.migrated, after.migrated );
   BOOST_CHECK_EQUAL( paged.dual_family, after.dual_family );
   BOOST_CHECK( paged.stake == after.stake );
   BOOST_CHECK( paged.stake_migrated == after.stake_migrated );

   // one page starting at alice
   const auto one = api.get_pq_migration_stats( 1, alice_id );
   BOOST_CHECK_EQUAL( one.accounts, 1u );
   BOOST_CHECK_EQUAL( one.migrated, 1u );
   BOOST_CHECK( one.next_start_id.valid() && *one.next_start_id == bob_id );

   // the configured limit applies
   BOOST_CHECK_THROW( api.get_pq_migration_stats( 51 ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( governance_readiness )
{ try {
   graphene::app::database_api api( db );
   const auto& gpo = db.get_global_properties();
   const auto r = api.get_pq_governance_readiness();
   BOOST_CHECK_EQUAL( r.active_witnesses, gpo.active_witnesses.size() );
   BOOST_CHECK_EQUAL( r.active_witnesses_with_pq_keys, 0u );
   BOOST_CHECK_EQUAL( r.active_witnesses_dual_family, 0u );
   BOOST_CHECK_EQUAL( r.active_committee_members, gpo.active_committee_members.size() );
   BOOST_CHECK_EQUAL( r.active_committee_members_dual_family_owner, 0u );

   // a committee member with a dual-family owner counts
   const account_id_type member = ( *gpo.active_committee_members.begin() )( db ).committee_member_account;
   set_authorities( member, init_account_priv_key, dual(), member( db ).active );
   generate_block();
   BOOST_CHECK_EQUAL( api.get_pq_governance_readiness().active_committee_members_dual_family_owner, 1u );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( feed_producer_readiness )
{ try {
   ACTORS( (alice)(bob) )
   graphene::app::database_api api( db );

   const asset_id_type usd_id = create_bitasset( "USDBIT", alice_id ).get_id();
   update_feed_producers( usd_id( db ), { alice_id, bob_id } );
   price_feed feed;
   feed.settlement_price = price( asset( 1, usd_id ), asset( 100 ) );
   feed.core_exchange_rate = feed.settlement_price;
   publish_feed( usd_id( db ), alice_id( db ), feed );
   publish_feed( usd_id( db ), bob_id( db ), feed );
   set_authorities( alice_id, alice_private_key, dual(), dual() );
   generate_block();

   auto r = api.get_pq_feed_producer_readiness( "USDBIT" );
   BOOST_CHECK( r.asset_id == usd_id );
   BOOST_REQUIRE_EQUAL( r.producers.size(), 2u );
   BOOST_CHECK_EQUAL( r.migrated, 1u );
   BOOST_CHECK_EQUAL( r.current_feeds, 2u );
   BOOST_CHECK_EQUAL( r.current_feeds_of_migrated, 1u );
   BOOST_CHECK_EQUAL( r.minimum_feeds, usd_id( db ).bitasset_data( db ).options.minimum_feeds );
   BOOST_CHECK( !r.all_migrated );
   BOOST_CHECK( !r.at_risk );
   for( const auto& p : r.producers )
   {
      BOOST_CHECK_EQUAL( p.migrated, p.producer == alice_id );
      BOOST_CHECK( p.feed_current && p.last_feed_time.valid() );
   }

   // the feeds expire: the asset is at risk
   generate_blocks( db.head_block_time() + usd_id( db ).bitasset_data( db ).options.feed_lifetime_sec + 60 );
   r = api.get_pq_feed_producer_readiness( usd_id( db ).symbol );
   BOOST_CHECK_EQUAL( r.current_feeds, 0u );
   BOOST_CHECK( r.at_risk );

   // a witness-fed asset: the producers are the active witnesses, none migrated
   set_expiration( db, trx );
   create_bitasset( "WITBIT", GRAPHENE_WITNESS_ACCOUNT, 100, witness_fed_asset );
   r = api.get_pq_feed_producer_readiness( "WITBIT" );
   BOOST_CHECK_EQUAL( r.producers.size(), GRAPHENE_WITNESS_ACCOUNT( db ).active.account_auths.size() );
   BOOST_CHECK_EQUAL( r.migrated, 0u );
   BOOST_CHECK( !r.all_migrated );

   // only market-issued assets
   BOOST_CHECK_THROW( api.get_pq_feed_producer_readiness( "1.3.0" ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( ecdsa_satisfiability )
{ try {
   const auto ec = public_key_type( fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "e" ) ) )
                                          .get_public_key() );
   const auto lat = pq_commitment_key( lattice_key.get_public_key() );
   const auto hsh = pq_commitment_key( hash_key.get_public_key() );
   const authority_lookup none = []( account_id_type ) -> const authority* { return nullptr; };
   BOOST_CHECK( can_be_satisfied_by_ecdsa( authority( 1, ec, 1 ), none, 2 ) );
   BOOST_CHECK( !can_be_satisfied_by_ecdsa( authority( 1, lat, 1 ), none, 2 ) );
   BOOST_CHECK( !can_be_satisfied_by_ecdsa( authority( 2, ec, 1, lat, 1 ), none, 2 ) );
   BOOST_CHECK( can_be_satisfied_by_ecdsa( authority( 1, ec, 1, lat, 1 ), none, 2 ) );
   BOOST_CHECK( !can_be_satisfied_by_ecdsa( authority( 2, lat, 1, hsh, 1 ), none, 2 ) );
   // addresses are secp256k1 key hashes
   authority with_address( 1, lat, 1 );
   with_address.address_auths[ address( ec ) ] = 1;
   BOOST_CHECK( can_be_satisfied_by_ecdsa( with_address, none, 2 ) );
   // account authorities: recursive, conservative for missing accounts and beyond the depth limit
   const authority pq_only( 1, lat, 1 );
   const authority_lookup lookup = [&pq_only]( account_id_type id ) -> const authority* {
      return id == account_id_type( 100 ) ? &pq_only : nullptr;
   };
   authority via( 1, lat, 1 );
   via.account_auths[ account_id_type( 100 ) ] = 1;
   BOOST_CHECK( !can_be_satisfied_by_ecdsa( via, lookup, 2 ) );
   BOOST_CHECK( can_be_satisfied_by_ecdsa( via, lookup, 0 ) );
   authority missing( 1, lat, 1 );
   missing.account_auths[ account_id_type( 101 ) ] = 1;
   BOOST_CHECK( can_be_satisfied_by_ecdsa( missing, lookup, 2 ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
