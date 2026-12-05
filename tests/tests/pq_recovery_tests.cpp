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
// Recovery commitments and the light profile (BSIP PQ-D sections 1 and 9, PQ-F section 1.2).

#include <boost/test/unit_test.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_recovery_object.hpp>

#include <fc/io/json.hpp>
#include <fc/io/raw.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;

namespace {

   fc::pq::private_key pq_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( label ) );
   }
   const public_key_type lattice_c = pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_65, "l" ).get_public_key() );
   const public_key_type lattice87_c = pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_87, "l87" ).get_public_key() );
   const public_key_type hash_c =
         pq_commitment_key( pq_key( fc::pq::scheme::slh_dsa_sha2_128f, "h" ).get_public_key() );

   authority dual_family_authority()
   {
      authority a;
      a.weight_threshold = 2;
      a.key_auths[lattice_c] = 1;
      a.key_auths[hash_c] = 1;
      return a;
   }

   pq_recovery_commitment_type test_commitment( const std::string& label )
   {
      const auto recovery = pq_key( fc::pq::scheme::slh_dsa_shake_256s, label );
      return to_recovery_commitment(
            fc::pq::recovery_commitment( recovery.get_public_key(), std::vector<char>( 32, 's' ) ) );
   }

   const fc::pq::private_key recovery_key_of_alice = pq_key( fc::pq::scheme::slh_dsa_shake_256s, "alice" );
   const fc::sha256 test_salt = []() {
      fc::sha256 salt;
      std::fill( salt.data(), salt.data() + salt.data_size(), 's' );
      return salt;
   }();

   struct pq_recovery_fixture : database_fixture
   {
      vector<recovery_completed_operation> completed;
      boost::signals2::scoped_connection completed_conn;

      pq_recovery_fixture()
      {
         completed_conn = db.applied_block.connect( [this]( const signed_block& ) {
            for( const auto& o : db.get_applied_operations() )
               if( o.valid() && o->op.is_type<recovery_completed_operation>() )
                  completed.push_back( o->op.get<recovery_completed_operation>() );
         } );
      }

      /// confirmed commitment of recovery_key_of_alice and a dual-family owner, set directly
      void prepare_recoverable( account_id_type a )
      {
         generate_block();
         db.modify( a( db ), []( account_object& o ) {
            o.recovery_commitment = test_commitment( "alice" );
            o.recovery_confirmed = true;
            o.owner = dual_family_authority();
         } );
         generate_block();
      }

      account_recovery_operation recovery_op( account_id_type account, account_id_type payer )
      {
         account_recovery_operation op;
         op.fee_paying_account = payer;
         op.account = account;
         op.new_owner = authority( 1, public_key_type( payer_new_key().get_public_key() ), 1 );
         op.new_active = op.new_owner;
         op.recovery_key = recovery_key_of_alice.get_public_key();
         op.salt = test_salt;
         return op;
      }

      static fc::ecc::private_key payer_new_key()
      {
         return fc::ecc::private_key::regenerate( fc::sha256::hash( std::string( "recovered" ) ) );
      }

      const pq_recovery_object* recovery_of( account_id_type a )const
      {
         const auto& idx = db.get_index_type<pq_recovery_index>().indices().get<by_account>();
         const auto itr = idx.find( a );
         return itr == idx.end() ? nullptr : &*itr;
      }

      /// takes a copy: generating blocks re-applies pending transactions, which recreates the objects
      void make_recovery_due( const pq_recovery_object& r )
      {
         const auto id = r.get_id();
         generate_blocks( r.effective_time );
         db.modify( id( db ), [this]( pq_recovery_object& o ) { o.effective_block_num = db.head_block_num() + 1; } );
         generate_block();
      }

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

      const pending_authority_change_object* pending_of( account_id_type a )const
      {
         const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
         const auto itr = idx.lower_bound( a );
         return ( itr != idx.end() && itr->account == a ) ? &*itr : nullptr;
      }

      void make_due( const pending_authority_change_object& c )
      {
         const auto id = c.get_id();
         generate_blocks( c.effective_time );
         db.modify( id( db ), [this]( pending_authority_change_object& o ) {
            o.effective_block_num = db.head_block_num() + 1;
         } );
         generate_block();
      }

      void set_owner_now( account_id_type a, const authority& owner )
      {
         db.modify( a( db ), [&owner]( account_object& o ) { o.owner = owner; } );
      }
   };
}

BOOST_FIXTURE_TEST_SUITE( pq_recovery_tests, pq_recovery_fixture )

BOOST_AUTO_TEST_CASE( commitment_serialization )
{ try {
   const auto c = test_commitment( "r" );
   BOOST_CHECK( is_set( c ) );
   BOOST_CHECK( !is_set( pq_recovery_commitment_type() ) );
   account_update_operation up;
   up.account = account_id_type( 7 );
   up.extensions.value.recovery_commitment = c;
   BOOST_CHECK( up.is_owner_update() );
   const auto copy = fc::json::from_string( fc::json::to_string( up ) ).as<account_update_operation>( 20 );
   BOOST_CHECK( *copy.extensions.value.recovery_commitment == c );
   BOOST_CHECK( fc::raw::unpack<account_update_operation>( fc::raw::pack( up ) ).extensions.value.recovery_commitment
                == up.extensions.value.recovery_commitment );

   // account_create: an all-zero commitment is meaningless
   account_create_operation ac = make_account( "x" );
   ac.extensions.value.recovery_commitment = pq_recovery_commitment_type();
   BOOST_CHECK_THROW( ac.validate(), fc::exception );
   ac.extensions.value.recovery_commitment = c;
   BOOST_CHECK_NO_THROW( ac.validate() );

   recovery_commitment_confirm_operation conf;
   conf.account = account_id_type( 7 );
   BOOST_CHECK_NO_THROW( conf.validate() );
   flat_set<account_id_type> active, owner;
   vector<authority> other;
   operation_get_required_authorities( conf, active, owner, other, false );
   BOOST_CHECK( owner.count( account_id_type( 7 ) ) == 1 );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( commitment_at_creation_needs_confirmation )
{ try {
   auto create = make_account( "rec-alice", public_key_type( init_account_priv_key.get_public_key() ) );
   create.extensions.value.recovery_commitment = test_commitment( "alice" );
   GRAPHENE_REQUIRE_THROW( push_unsigned( create ), fc::exception );   // before HF-PQ1
   recovery_commitment_confirm_operation conf;
   conf.account = committee_account;
   GRAPHENE_REQUIRE_THROW( push_unsigned( conf ), fc::exception );

   pass( HARDFORK_PQ1_TIME );
   push_unsigned( create );
   const auto& alice = get_account( "rec-alice" );
   const account_id_type alice_id = alice.get_id();
   BOOST_CHECK( alice.recovery_commitment == test_commitment( "alice" ) );
   BOOST_CHECK( !alice.recovery_confirmed );

   // the registrar's commitment needs the account's own dual-family owner
   conf.account = alice_id;
   GRAPHENE_REQUIRE_THROW( push_unsigned( conf ), fc::exception );     // ECDSA owner
   generate_block();
   set_owner_now( alice_id, dual_family_authority() );
   generate_block();
   push_unsigned( conf );
   BOOST_CHECK( alice_id( db ).recovery_confirmed );
   GRAPHENE_REQUIRE_THROW( push_unsigned( conf ), fc::exception );     // nothing left to confirm
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( commitment_update_is_owner_change )
{ try {
   ACTORS( (alice) );
   pass( HARDFORK_PQ1_TIME );

   account_update_operation up;
   up.account = alice_id;
   up.extensions.value.recovery_commitment = test_commitment( "alice" );
   push_unsigned( up );
   const auto* c = pending_of( alice_id );
   BOOST_REQUIRE( c != nullptr );
   BOOST_CHECK( c->is_owner_change );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );
   make_due( *c );
   BOOST_CHECK( alice_id( db ).recovery_commitment == test_commitment( "alice" ) );
   BOOST_CHECK( alice_id( db ).recovery_confirmed );   // set by the owner itself

   // all zero clears it, also as an owner change
   up.extensions.value.recovery_commitment = pq_recovery_commitment_type();
   push_unsigned( up );
   c = pending_of( alice_id );
   BOOST_REQUIRE( c != nullptr );
   make_due( *c );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );
   BOOST_CHECK( !alice_id( db ).recovery_confirmed );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( light_profile_after_pq2 )
{ try {
   ACTORS( (alice)(bob) );
   pass( HARDFORK_PQ2_TIME );

   account_update_operation light;
   light.account = alice_id;
   light.active = authority( 1, lattice_c, 1 );   // ML-DSA-65 only

   // needs a confirmed recovery commitment and a dual-family owner
   GRAPHENE_REQUIRE_THROW( push_unsigned( light ), fc::exception );
   generate_block();
   db.modify( alice_id( db ), []( account_object& a ) {
      a.recovery_commitment = test_commitment( "alice" );
      a.recovery_confirmed = false;
   } );
   set_owner_now( alice_id, dual_family_authority() );
   generate_block();
   GRAPHENE_REQUIRE_THROW( push_unsigned( light ), fc::exception );   // unconfirmed
   generate_block();
   db.modify( alice_id( db ), []( account_object& a ) { a.recovery_confirmed = true; } );
   generate_block();
   push_unsigned( light );
   BOOST_CHECK( pending_of( alice_id ) != nullptr );

   // only ML-DSA-65 keys qualify
   account_update_operation not_light = light;
   not_light.account = bob_id;
   generate_block();
   db.modify( bob_id( db ), []( account_object& a ) {
      a.recovery_commitment = test_commitment( "bob" );
      a.recovery_confirmed = true;
   } );
   set_owner_now( bob_id, dual_family_authority() );
   generate_block();
   not_light.active = authority( 1, lattice87_c, 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_light ), fc::exception );
   not_light.active = authority( 1, lattice_c, 1 );
   not_light.active->key_auths[public_key_type( bob_private_key.get_public_key() )] = 1;
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_light ), fc::exception );
   // a single-family owner in the same update disqualifies it
   not_light.active = authority( 1, lattice_c, 1 );
   not_light.owner = authority( 1, hash_c, 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( not_light ), fc::exception );
   not_light.owner.reset();
   push_unsigned( not_light );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( new_accounts_need_commitment_after_pq2 )
{ try {
   pass( HARDFORK_PQ2_TIME );
   auto create = make_account( "pq2-new" );
   create.owner = dual_family_authority();
   create.active = dual_family_authority();
   GRAPHENE_REQUIRE_THROW( push_unsigned( create ), fc::exception );   // PQ-F section 1.2
   create.extensions.value.recovery_commitment = test_commitment( "new" );
   push_unsigned( create );
   BOOST_CHECK( !get_account( "pq2-new" ).recovery_confirmed );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( recovery_operation_validation )
{ try {
   account_recovery_operation op = recovery_op( account_id_type( 7 ), account_id_type( 8 ) );
   BOOST_CHECK_NO_THROW( op.validate() );
   vector<authority> other;
   op.get_required_authorities( other );
   BOOST_REQUIRE_EQUAL( other.size(), 1u );
   BOOST_CHECK( other[0].key_auths.count( pq_commitment_key( op.recovery_key ) ) == 1 );
   flat_set<account_id_type> active, owner;
   vector<authority> other2;
   operation_get_required_authorities( op, active, owner, other2, false );
   BOOST_CHECK( active == flat_set<account_id_type>( { account_id_type( 8 ) } ) );   // only the payer
   BOOST_CHECK( owner.empty() );
   BOOST_CHECK( recovery_commitment_of( op.recovery_key, op.salt ) == test_commitment( "alice" ) );

   op.recovery_key = pq_key( fc::pq::scheme::slh_dsa_sha2_128f, "x" ).get_public_key();
   BOOST_CHECK_THROW( op.validate(), fc::exception );                 // only SLH-DSA-SHAKE-256s
   op = recovery_op( account_id_type( 7 ), account_id_type( 8 ) );
   op.new_owner = authority();
   BOOST_CHECK_THROW( op.validate(), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( uncontested_recovery )
{ try {
   ACTORS( (alice)(bob) );
   transfer( committee_account, alice_id, asset( 1000000 ) );
   transfer( committee_account, bob_id, asset( 1000000 ) );
   auto op = recovery_op( alice_id, bob_id );
   GRAPHENE_REQUIRE_THROW( push_unsigned( op ), fc::exception );      // before HF-PQ1
   pass( HARDFORK_PQ1_TIME );
   GRAPHENE_REQUIRE_THROW( push_unsigned( op ), fc::exception );      // no commitment

   // a pending change of alice, submitted before the recovery
   account_update_operation change;
   change.account = alice_id;
   change.active = authority( 1, public_key_type( alice_private_key.get_public_key() ), 2 );
   push_unsigned( change );
   const auto* pending = pending_of( alice_id );
   BOOST_REQUIRE( pending != nullptr );
   const auto change_id = pending->get_id();
   const auto change_due = pending->effective_time;

   prepare_recoverable( alice_id );
   auto wrong_salt = op;
   wrong_salt.salt = fc::sha256::hash( std::string( "other" ) );
   GRAPHENE_REQUIRE_THROW( push_unsigned( wrong_salt ), fc::exception );
   push_unsigned( op );
   const auto* r = recovery_of( alice_id );
   BOOST_REQUIRE( r != nullptr );
   BOOST_CHECK( r->effective_time == db.head_block_time() + pq_min_recovery_delay );
   GRAPHENE_REQUIRE_THROW( push_unsigned( op ), fc::exception );      // one recovery at a time
   generate_block();

   // frozen: nothing that needs alice's authority; receiving still works
   transfer_operation out;
   out.from = alice_id;
   out.to = bob_id;
   out.amount = asset( 1 );
   GRAPHENE_REQUIRE_THROW( push_unsigned( out ), fc::exception );
   transfer_operation in = out;
   in.from = bob_id;
   in.to = alice_id;
   push_unsigned( in );
   // the pending change does not execute during the freeze
   generate_blocks( change_due );
   db.modify( change_id( db ), [this]( pending_authority_change_object& o ) {
      o.effective_block_num = db.head_block_num();
   } );
   generate_block();
   BOOST_CHECK( db.find( change_id ) != nullptr );

   make_recovery_due( *recovery_of( alice_id ) );
   BOOST_CHECK( recovery_of( alice_id ) == nullptr );
   const auto& recovered = alice_id( db );
   BOOST_CHECK( recovered.owner == op.new_owner );
   BOOST_CHECK( recovered.active == op.new_active );
   BOOST_CHECK( !is_set( recovered.recovery_commitment ) );               // section 6: spent
   BOOST_CHECK( db.find( change_id ) == nullptr );                    // cancelled by the recovery
   BOOST_REQUIRE_EQUAL( completed.size(), 1u );
   BOOST_CHECK( completed[0].accepted );
   push_unsigned( out );                                              // no longer frozen
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( contest_and_withdrawals )
{ try {
   ACTORS( (alice)(bob) );
   transfer( committee_account, bob_id, asset( 1000000 ) );
   pass( HARDFORK_PQ1_TIME );
   prepare_recoverable( alice_id );
   const auto old_owner = alice_id( db ).owner;
   const auto old_active = alice_id( db ).active;

   // 1. contested, then the recovering side withdraws: the old owner keeps the account
   push_unsigned( recovery_op( alice_id, bob_id ) );
   recovery_contest_operation contest;
   contest.account = alice_id;
   recovery_contest_operation withdraw_contest = contest;
   withdraw_contest.withdraw_contest = true;
   GRAPHENE_REQUIRE_THROW( push_unsigned( withdraw_contest ), fc::exception );   // not contested
   push_unsigned( contest );
   BOOST_CHECK( recovery_of( alice_id )->contested );
   GRAPHENE_REQUIRE_THROW( push_unsigned( contest ), fc::exception );
   // the dispute freeze outlasts the delay
   make_recovery_due( *recovery_of( alice_id ) );
   BOOST_REQUIRE( recovery_of( alice_id ) != nullptr );
   BOOST_CHECK( completed.empty() );

   recovery_withdraw_operation withdraw;
   withdraw.fee_paying_account = bob_id;
   withdraw.account = alice_id;
   withdraw.recovery_key = recovery_key_of_alice.get_public_key();
   withdraw.salt = fc::sha256::hash( std::string( "other" ) );
   GRAPHENE_REQUIRE_THROW( push_unsigned( withdraw ), fc::exception );   // wrong salt
   withdraw.salt = test_salt;
   push_unsigned( withdraw );
   BOOST_CHECK( recovery_of( alice_id ) == nullptr );
   BOOST_CHECK( alice_id( db ).owner == old_owner );
   BOOST_CHECK( alice_id( db ).active == old_active );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );        // spent
   GRAPHENE_REQUIRE_THROW( push_unsigned( recovery_op( alice_id, bob_id ) ), fc::exception );
   generate_block();
   BOOST_REQUIRE_EQUAL( completed.size(), 1u );
   BOOST_CHECK( !completed[0].accepted );

   // 2. contested, then the owner withdraws the contest: the recovery completes at once
   prepare_recoverable( alice_id );
   push_unsigned( recovery_op( alice_id, bob_id ) );
   push_unsigned( contest );
   push_unsigned( withdraw_contest );
   BOOST_CHECK( recovery_of( alice_id ) == nullptr );
   BOOST_CHECK( alice_id( db ).owner == recovery_op( alice_id, bob_id ).new_owner );
   generate_block();
   BOOST_REQUIRE_EQUAL( completed.size(), 2u );
   BOOST_CHECK( completed[1].accepted );

   // only a dual-family owner can contest
   prepare_recoverable( alice_id );
   push_unsigned( recovery_op( alice_id, bob_id ) );
   generate_block();
   db.modify( alice_id( db ), []( account_object& o ) { o.owner = authority( 1, lattice_c, 1 ); } );
   generate_block();
   GRAPHENE_REQUIRE_THROW( push_unsigned( contest ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( recovery_needs_the_recovery_key_signature )
{ try {
   ACTORS( (alice)(bob) );
   transfer( committee_account, bob_id, asset( 1000000 ) );
   pass( HARDFORK_PQ1_TIME );
   prepare_recoverable( alice_id );

   signed_transaction_v2 trx;
   trx.operations.push_back( recovery_op( alice_id, bob_id ) );
   set_expiration( db, trx );
   trx.sign( bob_private_key, db.get_chain_id() );
   BOOST_CHECK_THROW( PUSH_TX( db, trx.to_signed_transaction() ), fc::exception );   // recovery key missing
   trx.sign( recovery_key_of_alice, db.get_chain_id() );
   PUSH_TX( db, trx.to_signed_transaction() );
   BOOST_CHECK( recovery_of( alice_id ) != nullptr );
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( guardians_validation )
{ try {
   const account_id_type self( 5 );
   pq_guardians_type g;
   BOOST_CHECK_NO_THROW( validate_guardians( g, self ) );            // none
   g.threshold = 1;
   BOOST_CHECK_THROW( validate_guardians( g, self ), fc::exception );
   g.accounts = { account_id_type( 6 ), account_id_type( 7 ) };
   BOOST_CHECK_NO_THROW( validate_guardians( g, self ) );
   g.threshold = 3;
   BOOST_CHECK_THROW( validate_guardians( g, self ), fc::exception );   // more than n
   g.threshold = 0;
   BOOST_CHECK_THROW( validate_guardians( g, self ), fc::exception );
   g.threshold = 1;
   g.accounts.insert( self );
   BOOST_CHECK_THROW( validate_guardians( g, self ), fc::exception );   // own guardian
   g.accounts.clear();
   for( uint64_t i = 10; i < 10 + pq_max_guardians + 1; ++i )
      g.accounts.insert( account_id_type( i ) );
   BOOST_CHECK_THROW( validate_guardians( g, self ), fc::exception );   // more than 10

   account_update_operation update;
   update.account = self;
   update.extensions.value.guardians = pq_guardians_type();
   BOOST_CHECK_NO_THROW( update.validate() );                          // clearing is an action
   BOOST_CHECK( update.is_owner_update() );

   dispute_resolve_operation vote;
   vote.guardian = vote.account = self;
   BOOST_CHECK_THROW( vote.validate(), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( guardians_decide_a_dispute )
{ try {
   ACTORS( (alice)(bob)(guard1)(guard2)(guard3) );
   transfer( committee_account, bob_id, asset( 1000000 ) );
   account_update_operation set;
   set.account = alice_id;
   pq_guardians_type g;
   g.threshold = 2;
   g.accounts = { guard1_id, guard2_id, guard3_id };
   set.extensions.value.guardians = g;
   GRAPHENE_REQUIRE_THROW( push_unsigned( set ), fc::exception );      // before HF-PQ1
   pass( HARDFORK_PQ1_TIME );
   GRAPHENE_REQUIRE_THROW( push_unsigned( set ), fc::exception );      // guardians are single-family
   generate_block();
   for( const auto id : g.accounts )
      set_owner_now( id, dual_family_authority() );
   generate_block();

   // setting guardians is an owner change
   push_unsigned( set );
   const auto* pending = pending_of( alice_id );
   BOOST_REQUIRE( pending != nullptr );
   BOOST_CHECK( pending->is_owner_change );
   BOOST_CHECK( !alice_id( db ).guardians.is_set() );
   make_due( *pending );
   BOOST_CHECK( alice_id( db ).guardians.accounts == g.accounts );
   BOOST_CHECK_EQUAL( alice_id( db ).guardians.threshold, 2 );

   recovery_contest_operation contest;
   contest.account = alice_id;
   dispute_resolve_operation vote;
   vote.guardian = guard1_id;
   vote.account = alice_id;
   vote.accept_recovery = true;

   // 1. two of three guardians accept the recovery
   prepare_recoverable( alice_id );
   const auto op = recovery_op( alice_id, bob_id );
   push_unsigned( op );
   GRAPHENE_REQUIRE_THROW( push_unsigned( vote ), fc::exception );     // no dispute yet
   push_unsigned( contest );
   auto outsider = vote;
   outsider.guardian = bob_id;
   GRAPHENE_REQUIRE_THROW( push_unsigned( outsider ), fc::exception ); // not a guardian
   push_unsigned( vote );
   GRAPHENE_REQUIRE_THROW( push_unsigned( vote ), fc::exception );     // same vote twice
   auto keep = vote;
   keep.guardian = guard2_id;
   keep.accept_recovery = false;
   push_unsigned( keep );
   BOOST_CHECK( recovery_of( alice_id ) != nullptr );                  // 1 : 1, undecided
   auto accept3 = vote;
   accept3.guardian = guard3_id;
   push_unsigned( accept3 );
   BOOST_CHECK( recovery_of( alice_id ) == nullptr );
   BOOST_CHECK( alice_id( db ).owner == op.new_owner );
   generate_block();
   BOOST_REQUIRE_EQUAL( completed.size(), 1u );
   BOOST_CHECK( completed[0].accepted );

   // 2. a guardian changes its vote; two keep the owner
   prepare_recoverable( alice_id );
   push_unsigned( op );
   push_unsigned( contest );
   push_unsigned( vote );                                             // guard1 accepts ...
   auto keep1 = vote;
   keep1.accept_recovery = false;
   push_unsigned( keep1 );                                            // ... then keeps the owner
   BOOST_CHECK( recovery_of( alice_id ) != nullptr );
   push_unsigned( keep );                                             // guard2 keeps the owner
   BOOST_CHECK( recovery_of( alice_id ) == nullptr );
   BOOST_CHECK( alice_id( db ).owner == dual_family_authority() );
   BOOST_CHECK( !is_set( alice_id( db ).recovery_commitment ) );     // spent either way
   generate_block();
   BOOST_REQUIRE_EQUAL( completed.size(), 2u );
   BOOST_CHECK( !completed[1].accepted );

   // a guardian that lost its dual-family owner cannot vote
   prepare_recoverable( alice_id );
   push_unsigned( op );
   push_unsigned( contest );
   generate_block();
   set_owner_now( guard1_id, authority( 1, lattice_c, 1 ) );
   generate_block();
   GRAPHENE_REQUIRE_THROW( push_unsigned( vote ), fc::exception );
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
