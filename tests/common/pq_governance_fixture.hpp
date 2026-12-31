/*
 * Copyright (c) 2026 BitShares PQC Build Space
 * The MIT License
 *
 * Shared fixture for committee-parameter governance tests
 * (governance_invariant_tests, activation_tests).
 *
 * Two things make a committee parameter proposal hard to push on a fresh
 * genesis:
 *
 *  1. chain_parameters carries a full fee schedule, and proposal_evaluator
 *     refuses to set fees for operations whose fee hardfork has not passed
 *     (proposal_evaluator.cpp, "Cannot set fees for ... before its hardfork
 *     time"). A genesis state predates every one of those hardforks, so the
 *     fixture drops the not-yet-valid fee entries once, instead of advancing
 *     the block clock past 2030 inside every test.
 *
 *  2. committee_member_update_global_parameters_operation is authorized by the
 *     committee account, whose active authority maintenance rebuilds from the
 *     elected committee on a live chain. Genesis has no such maintenance run,
 *     so the fixture wires the committee account to the eight init accounts
 *     with a 6-of-8 threshold.
 */

#pragma once

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/protocol/pq_signature.hpp>

#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/proposal_object.hpp>

#include <algorithm>
#include <cstdio>
#include <vector>

#include "database_fixture.hpp"

namespace graphene { namespace chain { namespace test {

/// Fee hardforks that gate entries in the genesis fee schedule. Each value is
/// the earliest block time at which the entry becomes legal to carry.
static const uint32_t PQ_GOV_HF_LIQUIDITY_POOL_TIME     = 1601312520;
static const uint32_t PQ_GOV_HF_CORE_1604_TIME          = 1700143200; // limit_order_update
static const uint32_t PQ_GOV_HF_BSIP_40_TIME            = 1893456000; // custom_authority
static const uint32_t PQ_GOV_HF_CORE_2351_TIME          = 1641909720; // samet fund
static const uint32_t PQ_GOV_HF_CORE_2362_TIME          = 1641909720; // credit offer
static const uint32_t PQ_GOV_HF_CORE_2595_TIME          = 1700143200; // credit deal update
static const uint32_t PQ_GOV_HF_CORE_2604_TIME          = 1700143200; // liquidity pool fee rates

/// fee_parameters static_variant tags, in operation order.
static const int PQ_GOV_TAG_CUSTOM_AUTHORITY_CREATE     = 54;
static const int PQ_GOV_TAG_CUSTOM_AUTHORITY_UPDATE     = 55;
static const int PQ_GOV_TAG_CUSTOM_AUTHORITY_DELETE     = 56;
static const int PQ_GOV_TAG_LIQUIDITY_POOL_CREATE       = 59;
static const int PQ_GOV_TAG_LIQUIDITY_POOL_DELETE       = 60;
static const int PQ_GOV_TAG_LIQUIDITY_POOL_DEPOSIT      = 61;
static const int PQ_GOV_TAG_LIQUIDITY_POOL_WITHDRAW     = 62;
static const int PQ_GOV_TAG_LIQUIDITY_POOL_EXCHANGE     = 63;
static const int PQ_GOV_TAG_SAMET_FUND_CREATE           = 64;
static const int PQ_GOV_TAG_SAMET_FUND_DELETE           = 65;
static const int PQ_GOV_TAG_SAMET_FUND_UPDATE           = 66;
static const int PQ_GOV_TAG_SAMET_FUND_BORROW           = 67;
static const int PQ_GOV_TAG_SAMET_FUND_REPAY            = 68;
static const int PQ_GOV_TAG_CREDIT_OFFER_CREATE         = 69;
static const int PQ_GOV_TAG_CREDIT_OFFER_DELETE         = 70;
static const int PQ_GOV_TAG_CREDIT_OFFER_UPDATE         = 71;
static const int PQ_GOV_TAG_CREDIT_OFFER_ACCEPT         = 72;
static const int PQ_GOV_TAG_CREDIT_DEAL_REPAY           = 73;
static const int PQ_GOV_TAG_CREDIT_DEAL_EXPIRED         = 74; // virtual
static const int PQ_GOV_TAG_LIQUIDITY_POOL_FEE_RATES    = 75;
static const int PQ_GOV_TAG_CREDIT_DEAL_UPDATE          = 76;
static const int PQ_GOV_TAG_LIMIT_ORDER_UPDATE          = 77;
static const int PQ_GOV_TAG_TRACK_B_FIRST               = 86;
static const int PQ_GOV_TAG_TRACK_B_LAST                = 111;
static const int PQ_GOV_TAG_TRACK_B_SECOND_FIRST        = 118;
static const int PQ_GOV_TAG_TRACK_B_SECOND_LAST         = 125;
static const int PQ_GOV_TAG_STEALTH_FIRST               = 112;
static const int PQ_GOV_TAG_STEALTH_LAST                = 117;

/// Committee proposals need a review period at least this long. Both values
/// match global_parameters.committee_proposal_review_period on the test chain.
static const uint32_t PQ_GOV_REVIEW_PERIOD = 1209600;
static const uint32_t PQ_GOV_TIMEOUT       = PQ_GOV_REVIEW_PERIOD + 300;

/// Remove fee entries whose hardfork has not passed at test_timestamp. The
/// genesis fee schedule contains every entry, because it is built from the
/// operation list, not from the block clock.
inline void pq_gov_remove_future_fee_entries( database_fixture& fixture, uint32_t test_timestamp )
{
   fixture.db.modify( fixture.db.get_global_properties(), [test_timestamp]( global_property_object& p )
   {
      fee_schedule& fs = p.parameters.get_mutable_fees();
      std::vector<int> tags_to_remove;

      if( test_timestamp < PQ_GOV_HF_LIQUIDITY_POOL_TIME )
      {
         tags_to_remove.push_back( PQ_GOV_TAG_LIQUIDITY_POOL_CREATE );
         tags_to_remove.push_back( PQ_GOV_TAG_LIQUIDITY_POOL_DELETE );
         tags_to_remove.push_back( PQ_GOV_TAG_LIQUIDITY_POOL_DEPOSIT );
         tags_to_remove.push_back( PQ_GOV_TAG_LIQUIDITY_POOL_WITHDRAW );
         tags_to_remove.push_back( PQ_GOV_TAG_LIQUIDITY_POOL_EXCHANGE );
      }
      if( test_timestamp < PQ_GOV_HF_CORE_1604_TIME )
         tags_to_remove.push_back( PQ_GOV_TAG_LIMIT_ORDER_UPDATE );
      if( test_timestamp < PQ_GOV_HF_BSIP_40_TIME )
      {
         tags_to_remove.push_back( PQ_GOV_TAG_CUSTOM_AUTHORITY_CREATE );
         tags_to_remove.push_back( PQ_GOV_TAG_CUSTOM_AUTHORITY_UPDATE );
         tags_to_remove.push_back( PQ_GOV_TAG_CUSTOM_AUTHORITY_DELETE );
      }
      if( test_timestamp < PQ_GOV_HF_CORE_2351_TIME )
      {
         tags_to_remove.push_back( PQ_GOV_TAG_SAMET_FUND_CREATE );
         tags_to_remove.push_back( PQ_GOV_TAG_SAMET_FUND_DELETE );
         tags_to_remove.push_back( PQ_GOV_TAG_SAMET_FUND_UPDATE );
         tags_to_remove.push_back( PQ_GOV_TAG_SAMET_FUND_BORROW );
         tags_to_remove.push_back( PQ_GOV_TAG_SAMET_FUND_REPAY );
      }
      if( test_timestamp < PQ_GOV_HF_CORE_2362_TIME )
      {
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_OFFER_CREATE );
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_OFFER_DELETE );
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_OFFER_UPDATE );
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_OFFER_ACCEPT );
      }
      if( test_timestamp < PQ_GOV_HF_CORE_2595_TIME )
      {
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_DEAL_REPAY );
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_DEAL_EXPIRED );
         tags_to_remove.push_back( PQ_GOV_TAG_CREDIT_DEAL_UPDATE );
      }
      if( test_timestamp < PQ_GOV_HF_CORE_2604_TIME )
         tags_to_remove.push_back( PQ_GOV_TAG_LIQUIDITY_POOL_FEE_RATES );

      if( test_timestamp < HARDFORK_ORACLE_TIME.sec_since_epoch() )
      {
          // All Track-B operations (86-111, 118-125) are fail-closed and gated
          // behind hardforks after genesis; remove their fee entries at genesis.
          for( int tag = PQ_GOV_TAG_TRACK_B_FIRST; tag <= PQ_GOV_TAG_TRACK_B_LAST; ++tag )
              tags_to_remove.push_back( tag );
          for( int tag = PQ_GOV_TAG_TRACK_B_SECOND_FIRST; tag <= PQ_GOV_TAG_TRACK_B_SECOND_LAST; ++tag )
              tags_to_remove.push_back( tag );

          // Stealth operations (112-117) are also gated behind stealth hardfork
          // (same timestamp as oracle hardfork); remove their fee entries.
          for( int tag = PQ_GOV_TAG_STEALTH_FIRST; tag <= PQ_GOV_TAG_STEALTH_LAST; ++tag )
              tags_to_remove.push_back( tag );
      }

      fs.parameters.erase(
         std::remove_if( fs.parameters.begin(), fs.parameters.end(),
            [&tags_to_remove]( const fee_parameters& fp )
            {
               return std::find( tags_to_remove.begin(), tags_to_remove.end(), fp.which() )
                      != tags_to_remove.end();
            } ),
         fs.parameters.end() );
   } );
}

/// Add a placeholder PQ signature so a legacy-signed transaction still passes
/// the sunset guard while pq_emergency_sunset is active. The signature is not
/// verified by the signature checks used in these tests.
inline void pq_gov_add_dummy_pq_signature( signed_transaction& trx )
{
   pq_signature_type dummy( 0, fc::sha256(), std::vector<char>( 4627, 0 ) );
   trx.pq_signatures.value.push_back( dummy );
}

struct pq_governance_fixture : database_fixture
{
   pq_governance_fixture()
   {
      pq_gov_remove_future_fee_entries( *this, db.head_block_time().sec_since_epoch() );

      // Elect the ten genesis witnesses as committee members.
      db.modify( db.get_global_properties(), []( global_property_object& p )
      {
         p.active_committee_members.clear();
         for( uint32_t i = 0; i < 10; ++i )
            p.active_committee_members.push_back( committee_member_id_type( i ) );
      } );

      // Give the committee account a 6-of-8 authority over the init accounts,
      // the state maintenance would reach on a live chain.
      db.modify( get_account( "committee-account" ), [this]( account_object& a )
      {
         a.active.clear();
         for( uint32_t i = 0; i < 8; ++i )
         {
            char name[16];
            std::snprintf( name, sizeof( name ), "init%d", i );
            a.active.account_auths[get_account( name ).get_id()] += 1;
         }
         a.active.set_weight_threshold( 6 );
      } );
   }

   /// Approve a proposal with all eight init accounts. Pass add_pq_signature
   /// once the emergency sunset is active, or the legacy-signed update is
   /// rejected before it is evaluated.
   void approve_proposal( const proposal_object& prop, bool add_pq_signature = false )
   {
      proposal_update_operation puo;
      puo.proposal = prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof( name ), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      if( add_pq_signature )
         pq_gov_add_dummy_pq_signature( trx );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   /// Create a committee parameter proposal that carries a placeholder PQ
   /// signature. Use this once the emergency sunset is active, where a
   /// legacy-only transaction is rejected before evaluation.
   template<typename T>
   const proposal_object& propose_with_pq_signature( const T& op )
   {
      proposal_create_operation cop;
      cop.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      cop.expiration_time = db.head_block_time() + PQ_GOV_TIMEOUT;
      cop.review_period_seconds = PQ_GOV_REVIEW_PERIOD;
      cop.proposed_ops.emplace_back( op );
      for( auto& o : cop.proposed_ops ) db.current_fee_schedule().set_fee( o.op );
      trx.operations.clear();
      trx.operations.push_back( cop );
      for( auto& o : trx.operations ) db.current_fee_schedule().set_fee( o );
      trx.validate();
      set_expiration( db, trx );
      pq_gov_add_dummy_pq_signature( trx );
      processed_transaction ptx = PUSH_TX( db, trx, ~0 );
      const operation_result& op_result = ptx.operation_results.front();
      trx.operations.clear();
      verify_asset_supplies( db );
      return db.get<proposal_object>( op_result.get<object_id_type>() );
   }

   /// Apply pending_parameters immediately, standing in for the next
   /// maintenance tick.
   void apply_pending_parameters()
   {
      db.modify( db.get_global_properties(), []( global_property_object& p )
      {
         if( p.pending_parameters )
         {
            p.parameters = std::move( *p.pending_parameters );
            p.pending_parameters.reset();
         }
      } );
   }
};

} } } // graphene::chain::test
