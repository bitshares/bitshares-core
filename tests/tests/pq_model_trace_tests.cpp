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
#include <boost/test/unit_test.hpp>
#include <boost/test/data/test_case.hpp>
#include <boost/test/data/monomorphic.hpp>

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/pending_authority_change_object.hpp>
#include <graphene/chain/pq_recovery_object.hpp>

#include <fc/io/json.hpp>

#include <algorithm>

#include "../common/database_fixture.hpp"
#include "pq_model_traces.hxx"

using namespace graphene::chain;
using namespace graphene::chain::test;

// BSIP PQ-D section 10: random walks of the model (formal/pq_account_security/model_check.py),
// replayed against the chain. After every step the chain state, seen through the model's
// abstraction, must equal the model state.
//
// - The model's holders are L (index 0) and A (index 1). An authority changed by x is x's
//   own (owner: a dual-family authority, active: an ECDSA key, recovery key: an SLH-DSA key).
// - Operations are pushed without signatures: authorization is covered by the authority
//   tests; this test checks delays, freezes, cancellations and recovery outcomes.
// - Moves are instantaneous in the model, so they stay in the pending state; blocks are made
//   only at model ticks. A tick advances time to the latest deadline of the timers that the
//   model lets expire. The chain's delays are not proportional to the model's ticks, so if a
//   timer that the model keeps would also expire by then, the rest of the trace is skipped
//   (and counted). The block-number part of the delays is lowered as in make_due().

namespace {

   using holders = vector<string>;   // sorted subset of { "A", "L" }

   const char* const names[2] = { "L", "A" };
   size_t index_of( const string& x ) { return x == "L" ? 0 : 1; }

   fc::pq::private_key pq_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( "trace-" + label ) );
   }

   authority dual_family( const std::string& label )
   {
      authority a;
      a.weight_threshold = 2;
      a.key_auths[pq_commitment_key( pq_key( fc::pq::scheme::ml_dsa_65, label ).get_public_key() )] = 1;
      a.key_auths[pq_commitment_key( pq_key( fc::pq::scheme::slh_dsa_sha2_128f, label ).get_public_key() )] = 1;
      return a;
   }

   authority ecdsa( const std::string& label )
   {
      return authority( 1, public_key_type( fc::ecc::private_key::regenerate(
                                               fc::sha256::hash( "trace-" + label ) ).get_public_key() ), 1 );
   }

   const fc::sha256 salt = fc::sha256::hash( std::string( "trace-salt" ) );

   /// Recovery keys: index 0 = L, 1 = A, 2 = the initial key
   const vector<fc::pq::private_key>& recovery_keys()
   {
      static const vector<fc::pq::private_key> keys{ pq_key( fc::pq::scheme::slh_dsa_shake_256s, "rk-L" ),
                                                     pq_key( fc::pq::scheme::slh_dsa_shake_256s, "rk-A" ),
                                                     pq_key( fc::pq::scheme::slh_dsa_shake_256s, "rk-0" ) };
      return keys;
   }
   pq_recovery_commitment_type commitment( size_t i )
   {
      return recovery_commitment_of( recovery_keys()[i].get_public_key(), salt );
   }

   holders sorted( holders h ) { std::sort( h.begin(), h.end() ); return h; }

   struct model_view
   {
      holders owner, active, rk;
      vector<vector<string>> pending;   // sorted [ kind, author ]
      fc::variant recovery;             // null or [ author, contested ]
      fc::variant freeze;               // null or confirmed
      holders changed, vault;

      fc::variant to_variant()const
      {
         constexpr uint32_t depth = 5;
         return fc::mutable_variant_object( "owner", fc::variant( owner, depth ) )
                ( "active", fc::variant( active, depth ) )( "rk", fc::variant( rk, depth ) )
                ( "pending", fc::variant( pending, depth ) )( "recovery", recovery )( "freeze", freeze )
                ( "changed", fc::variant( changed, depth ) )( "vault", fc::variant( vault, depth ) );
      }
   };

   struct trace_fixture : database_fixture
   {
      account_id_type alice, sentry, guardian;
      account_id_type actor_account[2];
      account_id_type vault_target[2];   ///< receives the actor's vault transfers
      holders initial_owner, initial_active, initial_rk;
      flat_set<string> changed;

      processed_transaction push( const operation& op )
      {
         signed_transaction t;
         t.operations.push_back( op );
         for( auto& o : t.operations ) db.current_fee_schedule().set_fee( o );
         graphene::chain::test::set_expiration( db, t );
         return PUSH_TX( db, t, ~0 );
      }

      void setup( const fc::variant_object& trace )
      {
         const auto stolen = trace["stolen"].as<flat_set<string>>( 2 );
         const auto holders_of = [&stolen]( const string& f ) {
            return stolen.count( f ) ? holders{ "A", "L" } : holders{ "L" };
         };
         initial_owner = holders_of( "owner" );
         initial_active = holders_of( "active" );
         initial_rk = holders_of( "recovery" );

         alice = create_account( "alice" ).get_id();
         sentry = create_account( "sentry" ).get_id();
         guardian = create_account( "guardian" ).get_id();
         actor_account[0] = create_account( "holder-l" ).get_id();
         actor_account[1] = create_account( "holder-a" ).get_id();
         vault_target[0] = create_account( "vault-l" ).get_id();
         vault_target[1] = create_account( "vault-a" ).get_id();
         for( const auto a : { alice, sentry, guardian, actor_account[0], actor_account[1] } )
            transfer( committee_account, a, asset( 100000000 ) );
         generate_blocks( HARDFORK_PQ1_TIME );
         generate_block();

         const bool with_guardians = trace["guardians"].as_bool();
         db.modify( alice( db ), [this,with_guardians]( account_object& a ) {
            a.owner = dual_family( "owner-0" );
            a.active = ecdsa( "active-0" );
            a.recovery_commitment = commitment( 2 );
            a.recovery_confirmed = true;
            a.sentinels = { sentry };
            if( with_guardians )
            {
               a.guardians.threshold = 1;
               a.guardians.accounts = { guardian };
            }
            a.vault_delay = pq_min_vault_delay;
         } );
         db.modify( guardian( db ), []( account_object& a ) { a.owner = dual_family( "guardian" ); } );
         generate_block();
      }

      authority owner_of( size_t x )const { return dual_family( string( "owner-" ) + names[x] ); }
      authority active_of( size_t x )const { return ecdsa( string( "active-" ) + names[x] ); }

      /// The recovery key matching the current commitment (its holders know it)
      const fc::pq::private_key& current_recovery_key()const
      {
         const auto& c = alice( db ).recovery_commitment;
         for( size_t i = 0; i < 3; ++i )
            if( c == commitment( i ) )
               return recovery_keys()[i];
         BOOST_FAIL( "No usable recovery key" );
         return recovery_keys()[0];
      }

      /// [ kind, author ] of a pending change of alice
      vector<string> describe( const pending_authority_change_object& p )const
      {
         if( p.op.is_type<transfer_operation>() )
            return { "vault", p.op.get<transfer_operation>().to == vault_target[0] ? "L" : "A" };
         BOOST_REQUIRE( p.op.is_type<account_update_operation>() );
         const auto& up = p.op.get<account_update_operation>();
         if( up.owner.valid() )
            return { "owner", *up.owner == owner_of( 0 ) ? "L" : "A" };
         BOOST_REQUIRE( up.active.valid() );
         return { "active", *up.active == active_of( 0 ) ? "L" : "A" };
      }

      vector<const pending_authority_change_object*> pendings()const
      {
         vector<const pending_authority_change_object*> result;
         const auto& idx = db.get_index_type<pending_authority_change_index>().indices().get<by_account>();
         for( auto itr = idx.lower_bound( alice ); itr != idx.end() && itr->account == alice; ++itr )
            result.push_back( &*itr );
         return result;
      }

      const pending_authority_change_object& pending( const vector<string>& target )const
      {
         for( const auto* p : pendings() )
            if( describe( *p ) == target )
               return *p;
         BOOST_FAIL( "No pending change " + fc::json::to_string( target ) );
         return *pendings().front();
      }

      const pq_recovery_object* recovery()const
      {
         const auto& idx = db.get_index_type<pq_recovery_index>().indices().get<by_account>();
         const auto itr = idx.find( alice );
         return itr == idx.end() ? nullptr : &*itr;
      }

      const pq_sentinel_freeze_object* active_freeze()const
      {
         for( const auto& f : db.get_index_type<pq_sentinel_freeze_index>().indices() )
            if( f.account == alice && f.is_active( db.head_block_time() ) )
               return &f;
         return nullptr;
      }

      model_view view()
      {
         const account_object& a = alice( db );
         model_view v;
         const auto who = [this]( const authority& auth, const authority& initial, const holders& init,
                                  bool owner ) -> holders {
            if( auth == initial )
               return init;
            for( size_t x = 0; x < 2; ++x )
               if( auth == ( owner ? owner_of( x ) : active_of( x ) ) )
               {
                  changed.insert( names[x] );
                  return { names[x] };
               }
            BOOST_FAIL( "Unexpected authority" );
            return {};
         };
         v.owner = who( a.owner, dual_family( "owner-0" ), initial_owner, true );
         v.active = who( a.active, ecdsa( "active-0" ), initial_active, false );
         if( !is_set( a.recovery_commitment ) )
            v.rk = {};
         else if( a.recovery_commitment == commitment( 2 ) )
            v.rk = initial_rk;
         else
            v.rk = { a.recovery_commitment == commitment( 0 ) ? "L" : "A" };
         for( const auto* p : pendings() )
            v.pending.push_back( describe( *p ) );
         std::sort( v.pending.begin(), v.pending.end() );
         if( const auto* r = recovery() )
            v.recovery = fc::variants{ fc::variant( r->new_owner == owner_of( 0 ) ? "L" : "A" ),
                                       fc::variant( r->contested ) };
         if( const auto* f = active_freeze() )
            v.freeze = fc::variant( f->confirmed );
         v.changed = holders( changed.begin(), changed.end() );
         for( size_t x = 0; x < 2; ++x )
            if( db.get_balance( vault_target[x], asset_id_type() ).amount > 0 )
               v.vault.push_back( names[x] );
         v.vault = sorted( v.vault );
         return v;
      }

      void move( const string& name, size_t x, const fc::variant_object& step )
      {
         const auto target = [&step]() { return step["target"].as<vector<string>>( 2 ); };
         const auto& rk = [this]() -> const fc::pq::private_key& { return current_recovery_key(); };
         if( name == "owner change" )
         {
            account_update_operation op;
            op.account = alice;
            op.owner = owner_of( x );
            op.extensions.value.recovery_commitment = commitment( x );   // the new owner's recovery key
            push( op );
         }
         else if( name == "active operation" )
         {
            account_update_operation op;
            op.account = alice;
            op.active = active_of( x );
            push( op );
         }
         else if( name == "vault operation" )
         {
            transfer_operation op;
            op.from = alice;
            op.to = vault_target[x];
            op.amount = asset( 1 );
            push( op );
         }
         else if( name == "owner cancels" )
         {
            pending_change_cancel_operation op;
            op.account = alice;
            op.change = pending( target() ).get_id();
            push( op );
         }
         else if( name == "recovery key cancels" || name == "co-sign" )
         {
            pending_change_recovery_operation op;
            op.fee_paying_account = actor_account[x];
            op.account = alice;
            op.change = pending( target() ).get_id();
            op.cancel = ( name == "recovery key cancels" );
            op.recovery_key = rk().get_public_key();
            op.salt = salt;
            push( op );
         }
         else if( name == "start recovery" )
         {
            account_recovery_operation op;
            op.fee_paying_account = actor_account[x];
            op.account = alice;
            op.new_owner = owner_of( x );
            op.new_active = active_of( x );
            op.recovery_key = rk().get_public_key();
            op.salt = salt;
            push( op );
         }
         else if( name == "withdraw recovery" )
         {
            recovery_withdraw_operation op;
            op.fee_paying_account = actor_account[x];
            op.account = alice;
            op.recovery_key = rk().get_public_key();
            op.salt = salt;
            push( op );
         }
         else if( name == "contest" || name == "withdraw contest" )
         {
            recovery_contest_operation op;
            op.account = alice;
            op.withdraw_contest = ( name == "withdraw contest" );
            push( op );
         }
         else if( name == "sentinel cancels" )
         {
            sentinel_cancel_operation op;
            op.sentinel = sentry;
            op.account = alice;
            op.change = pending( target() ).get_id();
            push( op );
         }
         else if( name == "sentinel freeze" )
         {
            sentinel_freeze_operation op;
            op.sentinel = sentry;
            op.account = alice;
            push( op );
         }
         else if( name == "confirm freeze" || name == "lift freeze" )
         {
            sentinel_freeze_confirm_operation op;
            op.account = alice;
            op.lift = ( name == "lift freeze" );
            push( op );
         }
         else if( name == "guardians accept" || name == "guardians keep owner" )
         {
            dispute_resolve_operation op;
            op.guardian = guardian;
            op.account = alice;
            op.accept_recovery = ( name == "guardians accept" );
            push( op );
         }
         else
            BOOST_FAIL( "Unknown move " + name );
      }

      /// Returns false if the chain's delays cannot reproduce this tick
      bool tick( const fc::variant_object& timers )
      {
         generate_block();   // commits the moves since the last tick
         vector<fc::time_point_sec> expiring, surviving;
         const auto classify = [&]( int64_t remaining, fc::time_point_sec deadline ) {
            if( remaining == 1 )
               expiring.push_back( deadline );
            else if( remaining >= 2 )
               surviving.push_back( deadline );
         };
         for( const auto& t : timers["pending"].get_array() )
         {
            const auto& e = t.get_array();
            if( e[2].as_int64() <= 0 )
               continue;   // already due: executes in the generate_block() above once unfrozen
            classify( e[2].as_int64(), pending( { e[0].as_string(), e[1].as_string() } ).effective_time );
         }
         if( !timers["recovery"].is_null() )
         {
            BOOST_REQUIRE( recovery() != nullptr );
            classify( timers["recovery"].as_int64(), recovery()->effective_time );
         }
         if( !timers["freeze"].is_null() )
         {
            BOOST_REQUIRE( active_freeze() != nullptr );
            classify( timers["freeze"].as_int64(), active_freeze()->expires );
         }
         const fc::time_point_sec now = db.head_block_time();
         fc::time_point_sec target = now + GRAPHENE_DEFAULT_BLOCK_INTERVAL;
         for( const auto& d : expiring )
            target = std::max( target, d );
         for( const auto& d : surviving )
            if( d <= target + 60 )
               return false;

         // the block-number part of the delays (make_due)
         const uint32_t next = db.head_block_num() + 1;
         for( const auto* p : pendings() )
            if( p->effective_time <= target )
               db.modify( *p, [next]( pending_authority_change_object& o ) { o.effective_block_num = next; } );
         if( const auto* r = recovery() )
            if( r->effective_time <= target )
               db.modify( *r, [next]( pq_recovery_object& o ) { o.effective_block_num = next; } );
         if( target > db.head_block_time() + GRAPHENE_DEFAULT_BLOCK_INTERVAL )
            generate_blocks( target );
         generate_block();
         generate_block();
         return true;
      }
   };

   size_t trace_count() { return sizeof( pq_model_traces::traces ) / sizeof( pq_model_traces::traces[0] ); }
   size_t skipped_ticks = 0;
}

BOOST_AUTO_TEST_SUITE( pq_model_trace_tests )

BOOST_DATA_TEST_CASE_F( trace_fixture, replay, boost::unit_test::data::xrange( trace_count() ), trace_index )
{ try {
   const fc::variant_object trace = fc::json::from_string( pq_model_traces::traces[trace_index] ).get_object();
   setup( trace );
   size_t n = 0;
   for( const auto& s : trace["steps"].get_array() )
   {
      const fc::variant_object& step = s.get_object();
      const string name = step["move"].as_string();
      BOOST_TEST_CONTEXT( "trace " << trace_index << " step " << n << " (" << name << ")" )
      {
         if( name == "tick" )
         {
            if( !tick( step["timers"].get_object() ) )
            {
               ++skipped_ticks;
               BOOST_TEST_MESSAGE( "trace " << trace_index << ": chain delays cannot reproduce step " << n );
               break;
            }
         }
         else
            move( name, index_of( step["actor"].as_string() ), step );
         const fc::variant_object& expected = step["post"].get_object();
         const fc::variant actual_v = view().to_variant();
         const fc::variant_object& actual = actual_v.get_object();
         bool same = true;
         for( const auto& field : expected )
         {
            const string e = fc::json::to_string( field.value() );
            const string a = fc::json::to_string( actual[field.key()] );
            BOOST_CHECK_MESSAGE( a == e, field.key() << ": chain " << a << ", model " << e );
            same = same && a == e;
         }
         if( !same )
            break;
      }
      ++n;
   }
   generate_block();
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_CASE( most_traces_replay_completely )
{
   // runs after the replays (test cases run in declaration order)
   BOOST_TEST_MESSAGE( "traces cut short by the chain's delays: " << skipped_ticks << " of " << trace_count() );
   BOOST_CHECK_LE( skipped_ticks * 4, trace_count() );   // at least three quarters replay completely
}

BOOST_AUTO_TEST_SUITE_END()
