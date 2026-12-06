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
// HF-PQ2 "require" and HF-PQ3 "sunset" (BSIP PQ-F sections 1 and 2) behind placeholder times.

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/balance_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/chain_property_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_rules.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/witness_object.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   fc::pq::private_key pq_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( label ) );
   }
   const public_key_type lattice_c = pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_65, "l" ).get_public_key() );
   const public_key_type hash_c =
         pq_commitment_key( pq_key( fc::pq::scheme::slh_dsa_sha2_128f, "h" ).get_public_key() );

   /// lattice AND hash-based key needed
   authority dual_family_authority()
   {
      authority a;
      a.weight_threshold = 2;
      a.key_auths[lattice_c] = 1;
      a.key_auths[hash_c] = 1;
      return a;
   }

   const auto memo_key_with_ecdh = fc::pq::hybrid::private_key::derive( std::vector<char>( 32, 'm' ), "memo", 0, true );
   const auto memo_key_mlkem = fc::pq::hybrid::private_key::derive( std::vector<char>( 32, 'm' ), "memo", 0, false );

   struct pq_sunset_fixture : database_fixture
   {
      processed_transaction push_unsigned( const operation& op )
      {
         signed_transaction t;
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         return PUSH_TX( db, t, ~0 );
      }

      void pass( fc::time_point_sec hf )
      {
         generate_blocks( hf );
         generate_block();
      }

      size_t pending_changes()const
      {
         return db.get_index_type<pending_authority_change_index>().indices().size();
      }
   };
}

BOOST_FIXTURE_TEST_SUITE( pq_sunset_tests, pq_sunset_fixture )

BOOST_AUTO_TEST_CASE( hardfork_order )
{
   BOOST_CHECK( HARDFORK_PQ1_TIME < HARDFORK_PQ2_TIME );
   BOOST_CHECK( HARDFORK_PQ2_TIME < HARDFORK_PQ3_TIME );
}

BOOST_AUTO_TEST_CASE( memo_and_htlc_rules )
{ try {
   const auto pq1 = HARDFORK_PQ1_TIME, pq2 = HARDFORK_PQ2_TIME, pq3 = HARDFORK_PQ3_TIME;

   transfer_operation t;
   t.memo = memo_data();
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( t, pq1 ) );
   BOOST_CHECK_THROW( pq_check_sunset_rules( t, pq2 ), fc::exception );   // section 1.4: v1 memo
   t.memo.reset();
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( t, pq3 ) );

   override_transfer_operation ot;
   ot.memo = memo_data();
   BOOST_CHECK_THROW( pq_check_sunset_rules( ot, pq2 ), fc::exception );
   withdraw_permission_claim_operation wc;
   wc.memo = memo_data();
   BOOST_CHECK_THROW( pq_check_sunset_rules( wc, pq2 ), fc::exception );
   asset_issue_operation ai;
   ai.memo = memo_data();
   BOOST_CHECK_THROW( pq_check_sunset_rules( ai, pq2 ), fc::exception );

   // HTLC: only SHA-256 and SHA3-256 (HTLC v2, PQ-E section 4) after HF-PQ2
   htlc_create_operation h;
   h.preimage_hash = htlc_algo_sha3_256::hash_of( "x", 1 );
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( h, pq2 ) );
   h.preimage_hash = fc::ripemd160::hash( std::string( "x" ) );
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( h, pq1 ) );
   BOOST_CHECK_THROW( pq_check_sunset_rules( h, pq2 ), fc::exception );
   h.preimage_hash = fc::hash160::hash( std::string( "x" ) );
   BOOST_CHECK_THROW( pq_check_sunset_rules( h, pq2 ), fc::exception );
   h.preimage_hash = fc::sha256::hash( std::string( "x" ) );
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( h, pq3 ) );
   h.extensions.value.memo = memo_data();
   BOOST_CHECK_THROW( pq_check_sunset_rules( h, pq2 ), fc::exception );

   // section 2.6: no ECDH memo components after HF-PQ3
   const auto chain_id = db.get_chain_id();
   transfer_operation v2;
   v2.extensions.value.memo_v2 = seal_memo_v2( chain_id, {}, memo_key_with_ecdh.get_public_key(), "x" );
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( v2, pq2 ) );
   BOOST_CHECK_THROW( pq_check_sunset_rules( v2, pq3 ), fc::exception );
   v2.extensions.value.memo_v2 = seal_memo_v2( chain_id, {}, memo_key_mlkem.get_public_key(), "x" );
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( v2, pq3 ) );

   account_update_operation up;
   up.new_options = account_options();
   up.new_options->extensions.value.memo_pq_key = memo_key_with_ecdh.get_public_key();
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( up, pq2 ) );
   BOOST_CHECK_THROW( pq_check_sunset_rules( up, pq3 ), fc::exception );
   up.new_options->extensions.value.memo_pq_key = memo_key_mlkem.get_public_key();
   BOOST_CHECK_NO_THROW( pq_check_sunset_rules( up, pq3 ) );
   account_create_operation ac;
   ac.options.extensions.value.memo_pq_key = memo_key_with_ecdh.get_public_key();
   BOOST_CHECK_THROW( pq_check_sunset_rules( ac, pq3 ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( dual_family_authorities_after_pq2 )
{ try {
   ACTORS( (alice)(bob) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   pass( HARDFORK_PQ1_TIME );

   account_update_operation ecdsa_active;
   ecdsa_active.account = alice_id;
   ecdsa_active.active = authority( 1, public_key_type( alice_private_key.get_public_key() ), 1 );
   push_unsigned( ecdsa_active );   // allowed until HF-PQ2 (delayed by PQ-C)
   const auto before = pending_changes();

   pass( HARDFORK_PQ2_TIME );
   GRAPHENE_REQUIRE_THROW( push_unsigned( ecdsa_active ), fc::exception );
   // ECDSA weight that cannot reach the threshold alone is fine
   account_update_operation mixed = ecdsa_active;
   mixed.active = dual_family_authority();
   mixed.active->weight_threshold = 3;
   mixed.active->key_auths[public_key_type( alice_private_key.get_public_key() )] = 1;
   push_unsigned( mixed );
   BOOST_CHECK_EQUAL( pending_changes(), before + 1 );
   // an account authority counts with the families of that account's active authority
   account_update_operation via_account = ecdsa_active;
   via_account.account = bob_id;
   via_account.active = authority( 1, alice_id, 1 );   // alice's active is still ECDSA-only
   GRAPHENE_REQUIRE_THROW( push_unsigned( via_account ), fc::exception );

   account_update_operation ecdsa_owner;
   ecdsa_owner.account = bob_id;
   ecdsa_owner.owner = authority( 1, public_key_type( bob_private_key.get_public_key() ), 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( ecdsa_owner ), fc::exception );

   // new accounts
   auto create = make_account( "pq2-ecdsa", public_key_type( alice_private_key.get_public_key() ) );
   GRAPHENE_REQUIRE_THROW( push_unsigned( create ), fc::exception );
   create.name = "pq2-dual";
   create.owner = dual_family_authority();
   create.active = dual_family_authority();
   create.extensions.value.recovery_commitment = pq_recovery_commitment_type();
   create.extensions.value.recovery_commitment->data()[0] = 1;   // PQ-F section 1.2 (see pq_recovery_tests)
   push_unsigned( create );
   BOOST_CHECK( db.get_index_type<account_index>().indices().get<by_name>().count( "pq2-dual" ) == 1 );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( memo_v1_rejected_after_pq2 )
{ try {
   ACTORS( (alice)(bob) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer_operation t;
   t.from = alice_id;
   t.to = bob_id;
   t.amount = asset( 100 );
   t.memo = memo_data();
   t.memo->set_message( alice_private_key, bob_private_key.get_public_key(), "v1" );
   pass( HARDFORK_PQ1_TIME );
   push_unsigned( t );
   pass( HARDFORK_PQ2_TIME );
   GRAPHENE_REQUIRE_THROW( push_unsigned( t ), fc::exception );
   t.memo.reset();
   push_unsigned( t );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( witness_schedule_after_pq2 )
{ try {
   pass( HARDFORK_PQ1_TIME );
   const auto active_before = db.get_global_properties().active_witnesses;
   BOOST_REQUIRE( active_before.size() > 1 );

   // no witness has keys: liveness guard keeps the vote-based schedule
   pass( HARDFORK_PQ2_TIME );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( db.get_global_properties().active_witnesses == active_before );

   // only a witness with dual-family keys is scheduled
   const witness_id_type w = *active_before.begin();
   db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys = { lattice_c, hash_c }; } );
   const witness_id_type half = *active_before.rbegin();
   db.modify( half( db ), []( witness_object& o ) { o.pq_signing_keys = { lattice_c }; } );
   BOOST_CHECK( pq_witness_is_dual_family( w( db ), {} ) );
   BOOST_CHECK( !pq_witness_is_dual_family( half( db ), {} ) );
   // with every hash-based scheme disabled, the lattice key is enough
   flat_set<uint8_t> no_hash;
   for( uint8_t id = 1; id < 16; ++id )
      if( fc::pq::is_supported( id )
          && fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( id ) ).fam == fc::pq::family::hash_based )
         no_hash.insert( id );
   BOOST_CHECK( pq_witness_is_dual_family( half( db ), no_hash ) );

   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( db.get_global_properties().active_witnesses == flat_set<witness_id_type>( { w } ) );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( ecdsa_sunset_at_pq3 )
{ try {
   ACTORS( (alice)(bob) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   pass( HARDFORK_PQ2_TIME );
   generate_blocks( HARDFORK_PQ3_TIME - fc::days( 1 ) );

   // a pending change submitted with ECDSA signatures only (v1 transaction)
   account_update_operation up;
   up.account = alice_id;
   up.active = dual_family_authority();
   push_unsigned( up );
   BOOST_REQUIRE_EQUAL( pending_changes(), 1u );
   BOOST_REQUIRE( db.get_index_type<pending_authority_change_index>().indices().begin()->effective_time
                  > HARDFORK_PQ3_TIME );

   // two proposals: one approved with an ECDSA key, one with a post-quantum key only
   proposal_create_operation pc;
   pc.fee_paying_account = bob_id;
   pc.expiration_time = HARDFORK_PQ3_TIME + fc::days( 2 );
   transfer_operation t;
   t.from = alice_id;
   t.to = bob_id;
   t.amount = asset( 1 );
   pc.proposed_ops.emplace_back( t );
   const proposal_id_type p_ecdsa { push_unsigned( pc ).operation_results[0].get<object_id_type>() };
   const proposal_id_type p_pq { push_unsigned( pc ).operation_results[0].get<object_id_type>() };
   generate_block();
   db.modify( p_ecdsa( db ), []( proposal_object& p ) {
      p.available_key_approvals.insert( public_key_type( fc::ecc::private_key::regenerate(
                                        fc::sha256::hash( std::string( "k" ) ) ).get_public_key() ) );
   } );
   db.modify( p_pq( db ), []( proposal_object& p ) { p.available_key_approvals.insert( lattice_c ); } );

   // a signed v1 transaction is fine until HF-PQ3
   signed_transaction v1;
   t.amount = asset( 2 );
   v1.operations.push_back( t );
   set_expiration( db, v1 );
   sign( v1, alice_private_key );
   PUSH_TX( db, v1, ~0 );

   pass( HARDFORK_PQ3_TIME );
   BOOST_CHECK_EQUAL( pending_changes(), 0u );          // section 2.3
   BOOST_CHECK( db.find( p_ecdsa ) == nullptr );         // section 2.4
   BOOST_CHECK( db.find( p_pq ) != nullptr );

   // section 2.1: v1 transactions and ECDSA signatures are rejected
   signed_transaction late;
   t.amount = asset( 3 );
   late.operations.push_back( t );
   set_expiration( db, late );
   sign( late, alice_private_key );
   GRAPHENE_REQUIRE_THROW( PUSH_TX( db, late, ~0 ), fc::exception );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( witness_schedule_after_liveness_time )
{ try {
   ACTORS( (extra) );
   upgrade_to_lifetime_member( extra_id );
   const witness_id_type extra_witness = create_witness( extra_id, init_account_priv_key ).get_id();
   pass( HARDFORK_PQ1_TIME );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   const auto active_before = db.get_global_properties().active_witnesses;
   BOOST_REQUIRE( !active_before.count( extra_witness ) );
   BOOST_REQUIRE( active_before.size() >= db.get_chain_properties().immutable_parameters.min_witness_count );

   // all active witnesses but one, and the extra witness, get post-quantum keys
   const witness_id_type left_out = *active_before.begin();
   for( const auto& w : active_before )
      if( w != left_out )
         db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys = { lattice_c }; } );
   db.modify( extra_witness( db ), []( witness_object& o ) { o.pq_signing_keys = { hash_c }; } );
   BOOST_CHECK( pq_witness_has_pq_keys( extra_witness( db ), {} ) );
   BOOST_CHECK( !pq_witness_has_pq_keys( left_out( db ), {} ) );

   // before the liveness time nothing changes
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( db.get_global_properties().active_witnesses == active_before );

   // afterwards PQ-ready witnesses fill the schedule
   pass( pq_liveness_time() );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   auto expected = active_before;
   expected.erase( left_out );
   expected.insert( extra_witness );
   BOOST_CHECK( db.get_global_properties().active_witnesses == expected );

   // too few PQ-ready witnesses: the vote-based schedule stays
   generate_block();
   db.modify( extra_witness( db ), []( witness_object& o ) { o.pq_signing_keys.clear(); } );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( db.get_global_properties().active_witnesses == active_before );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( committee_approvals_after_liveness_time )
{ try {
   ACTORS( (alice) );
   const auto propose = [&]() {
      committee_member_update_global_parameters_operation cop;
      cop.new_parameters = db.get_global_properties().parameters;
      proposal_create_operation p;
      p.fee_paying_account = alice_id;
      p.proposed_ops.emplace_back( cop );
      p.review_period_seconds = db.get_global_properties().parameters.committee_proposal_review_period;
      p.expiration_time = db.head_block_time() + *p.review_period_seconds + 3600;
      const auto r = push_unsigned( p );
      generate_block();
      const proposal_id_type pid{ r.operation_results.front().get<object_id_type>() };
      flat_set<account_id_type> members;
      for( const auto& m : GRAPHENE_COMMITTEE_ACCOUNT( db ).active.account_auths )
         members.insert( m.first );
      db.modify( pid( db ), [&members]( proposal_object& o ) { o.available_active_approvals = members; } );
      return pid;
   };
   pass( HARDFORK_PQ1_TIME );
   const auto before = propose();
   BOOST_CHECK( before( db ).is_authorized_to_execute( db ) );

   pass( pq_liveness_time() );
   // Liveness guard: no PQ-ready committee member yet, so every approval still counts
   const auto guarded = propose();
   BOOST_CHECK( guarded( db ).is_authorized_to_execute( db ) );
   generate_block();

   // Enough PQ-ready members (min_committee_member_count): alice joins the committee
   // authority with a single-family owner and the threshold needs every member
   for( const auto& m : GRAPHENE_COMMITTEE_ACCOUNT( db ).active.account_auths )
      db.modify( m.first( db ), []( account_object& a ) { a.owner = dual_family_authority(); } );
   db.modify( GRAPHENE_COMMITTEE_ACCOUNT( db ), [alice_id]( account_object& a ) {
      a.active.account_auths[ alice_id ] = 1;
      a.active.weight_threshold = 0;
      for( const auto& m : a.active.account_auths )
         a.active.weight_threshold += m.second;
   } );
   const auto after = propose();
   BOOST_CHECK( after( db ).available_active_approvals.count( alice_id ) );
   BOOST_CHECK( !pq_counted_approvals( db, after( db ), after( db ).available_active_approvals ).count( alice_id ) );
   BOOST_CHECK( !after( db ).is_authorized_to_execute( db ) );   // alice's approval does not count
   generate_block();
   db.modify( alice_id( db ), []( account_object& a ) { a.owner = dual_family_authority(); } );
   BOOST_CHECK( after( db ).is_authorized_to_execute( db ) );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( blocks_need_pq_witness_keys_after_sunset )
{ try {
   pass( HARDFORK_PQ3_TIME );
   const auto lattice = pq_key( fc::pq::scheme::ml_dsa_65, "l" );
   const witness_id_type w = db.get_scheduled_witness( 1 );
   BOOST_REQUIRE( w( db ).pq_signing_keys.empty() );

   // section 2, block level: a witness without post-quantum keys cannot produce blocks any more
   GRAPHENE_REQUIRE_THROW( db.generate_block( db.get_slot_time( 1 ), w, init_account_priv_key,
                                              database::skip_nothing ), fc::exception );

   // with a key it can (this first post-quantum signed block also carries the history anchor)
   db.modify( w( db ), []( witness_object& o ) { o.pq_signing_keys = { lattice_c }; } );
   const auto b = db.generate_block( db.get_slot_time( 1 ), w, init_account_priv_key, { lattice },
                                     database::skip_nothing );
   BOOST_CHECK( db.head_block_id() == b.id() );
   BOOST_CHECK( b.extensions.value.history_anchor.valid() );

   // only witnesses with keys are scheduled, however few
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   generate_block();
   BOOST_CHECK( db.get_global_properties().active_witnesses == flat_set<witness_id_type>( { w } ) );
   generate_blocks( 3 );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( genesis_balances_unclaimable_after_sunset )
{ try {
   // PQ-F section 2.7: a balance claim needs a signature by the ECDSA key behind the address,
   // so unclaimed balances can no longer be claimed after the sunset. There is no deadline.
   ACTORS( (alice) );
   transfer( committee_account, alice_id, asset( 1000000 ) );   // pays post-quantum signature fees
   generate_block();
   const auto owner_key = fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "genesis" ) ) );
   const public_key_type owner_pub = owner_key.get_public_key();
   const auto make_balance = [&]() {
      return db.create<balance_object>( [&owner_pub]( balance_object& b ) {
         b.owner = address( owner_pub );
         b.balance = asset( 1000 );
      } ).get_id();
   };
   const balance_id_type early = make_balance();
   const balance_id_type late = make_balance();
   db.adjust_balance( committee_account, -asset( 2000 ) );   // funds the balances, keeps the supply
   // the depositing account (the fee payer) has post-quantum keys only
   db.modify( alice_id( db ), []( account_object& a ) {
      a.owner = dual_family_authority();
      a.active = dual_family_authority();
   } );
   generate_block();
   pass( HARDFORK_PQ1_TIME );

   // the same transaction before and after the sunset: alice's post-quantum signatures and an
   // ECDSA signature by the key behind the balance's address
   const auto claim = [&]( balance_id_type id ) {
      balance_claim_operation op;
      op.deposit_to_account = alice_id;
      op.balance_to_claim = id;
      op.balance_owner_key = owner_pub;
      op.total_claimed = asset( 1000 );
      signed_transaction_v2 t;
      t.operations.push_back( op );
      for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
      set_expiration( db, t );
      t.sign( pq_key( fc::pq::scheme::ml_dsa_65, "l" ), db.get_chain_id() );
      t.sign( pq_key( fc::pq::scheme::slh_dsa_sha2_128f, "h" ), db.get_chain_id() );
      t.sign( owner_key, db.get_chain_id() );
      return t.to_signed_transaction();
   };

   const share_type before = db.get_balance( alice_id, asset_id_type() ).amount;
   PUSH_TX( db, claim( early ), database::skip_nothing );
   BOOST_CHECK( db.find( early ) == nullptr );
   const share_type after_early = db.get_balance( alice_id, asset_id_type() ).amount;
   BOOST_CHECK( after_early > before );
   generate_block();

   pass( HARDFORK_PQ2_TIME );
   pass( HARDFORK_PQ3_TIME );
   GRAPHENE_REQUIRE_THROW( PUSH_TX( db, claim( late ), database::skip_nothing ), fc::exception );
   generate_block();
   BOOST_CHECK( db.find( late ) != nullptr );   // nothing is confiscated
   BOOST_CHECK_EQUAL( late( db ).balance.amount.value, 1000 );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
