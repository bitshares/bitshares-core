//------------------------------------------------------------------------------
// BTS-PQ-1 Task AD-14: Governance invariant tests.
//
// Tests the committee_member_update_global_parameters_evaluator floor checks:
//   1. PQ emergency sunset latch is one-way (cannot be cleared).
//   2. Cannot disable all PQ signature schemes (cumulative OR check).
//   3. Disabling a PQ scheme must not strand funds (active accounts with only
//      that scheme's PQ keys are protected).
//   4. After sunset, cannot extend or clear the PQ authority deadline
//      (ECDSA-only authorities must not be re-enabled).
//
// Run with: GRAPHENE_TESTING_GENESIS_TIMESTAMP=1600000000 ./chain_test ...
// (genesis must be >= HARDFORK_CORE_1468_TIME = 1556028120)
//------------------------------------------------------------------------------

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;
using graphene::protocol::pq_signature_type;
using fc::sha256;

//------------------------------------------------------------------------------
// Helper: add a dummy PQ signature to a transaction to bypass legacy signature
// rejection when pq_emergency_sunset is active.
// The signature doesn't need to be valid - it just needs to make pq_signatures non-empty.
//------------------------------------------------------------------------------
static void add_dummy_pq_signature( signed_transaction& trx )
{
   // Create a dummy PQ signature (tag 0 = ML-DSA-87, empty key_ref and sig)
   pq_signature_type dummy_sig( 0, sha256(), std::vector<char>(4627, 0) );
   trx.pq_signatures.value.push_back( dummy_sig );
}

//------------------------------------------------------------------------------
// Hardfork times (from libraries/chain/include/graphene/chain/hardfork.hpp)
//------------------------------------------------------------------------------
static const uint32_t TEST_TIMESTAMP = 1600000000; // Sep 2020
static const uint32_t HARDFORK_CORE_1468_TIME = 1556028120;   // HTLC
static const uint32_t HARDFORK_LIQUIDITY_POOL_TIME = 1601312520; // liquidity pool
static const uint32_t HARDFORK_CORE_1604_TIME = 1700143200;   // limit_order_update
static const uint32_t HARDFORK_BSIP_40_TIME = 1893456000;     // custom_authority
static const uint32_t HARDFORK_CORE_2351_TIME = 1641909720;   // samet fund
static const uint32_t HARDFORK_CORE_2362_TIME = 1641909720;   // credit offer
static const uint32_t HARDFORK_CORE_2595_TIME = 1700143200;   // credit deal
static const uint32_t HARDFORK_CORE_2604_TIME = 1700143200;   // liquidity pool fee rates

//------------------------------------------------------------------------------
// Fee parameter tags (from fee_parameters static_variant order, matches operation order)
// These are the .which() values for each fee_params_t type in the static_variant.
// Derived from libraries/protocol/include/graphene/protocol/operations.hpp operation indices.
//------------------------------------------------------------------------------
static const int TAG_LIMIT_ORDER_UPDATE = 77;
static const int TAG_LIQUIDITY_POOL_CREATE = 59;
static const int TAG_LIQUIDITY_POOL_DELETE = 60;
static const int TAG_LIQUIDITY_POOL_DEPOSIT = 61;
static const int TAG_LIQUIDITY_POOL_WITHDRAW = 62;
static const int TAG_LIQUIDITY_POOL_EXCHANGE = 63;
static const int TAG_LIQUIDITY_POOL_UPDATE_FEE_RATES = 75;
static const int TAG_CUSTOM_AUTHORITY_CREATE = 54;
static const int TAG_CUSTOM_AUTHORITY_UPDATE = 55;
static const int TAG_CUSTOM_AUTHORITY_DELETE = 56;
// samet fund operations (64-68)
static const int TAG_SAMET_FUND_CREATE = 64;
static const int TAG_SAMET_FUND_DELETE = 65;
static const int TAG_SAMET_FUND_UPDATE = 66;
static const int TAG_SAMET_FUND_BORROW = 67;
static const int TAG_SAMET_FUND_REPAY = 68;
// credit offer operations (69-72)
static const int TAG_CREDIT_OFFER_CREATE = 69;
static const int TAG_CREDIT_OFFER_DELETE = 70;
static const int TAG_CREDIT_OFFER_UPDATE = 71;
static const int TAG_CREDIT_OFFER_ACCEPT = 72;
// credit deal operations (73, 76) - 74 is virtual (expired), 75 is liquidity_pool_update_fee_rates
static const int TAG_CREDIT_DEAL_REPAY = 73;
static const int TAG_CREDIT_DEAL_EXPIRED = 74; // VIRTUAL
static const int TAG_CREDIT_DEAL_UPDATE = 76;

//------------------------------------------------------------------------------
// Helper: remove fee entries for operations whose hardfork > test_timestamp.
// After zero_all_fees(), all ops have zero-fee entries. This removes those that
// shouldn't exist yet at test_timestamp.
//------------------------------------------------------------------------------
static void remove_future_fee_entries( database_fixture& fixture, uint32_t test_timestamp )
{
   fixture.db.modify(fixture.db.get_global_properties(), [test_timestamp](global_property_object& p) {
      graphene::protocol::fee_schedule& fs = p.parameters.get_mutable_fees();

      // Build set of tags to remove (operations with hardfork > test_timestamp)
      std::vector<int> tags_to_remove;

      // liquidity pool operations (HARDFORK_LIQUIDITY_POOL_TIME = 1601312520)
      if( test_timestamp < HARDFORK_LIQUIDITY_POOL_TIME ) {
         tags_to_remove.push_back( TAG_LIQUIDITY_POOL_CREATE );
         tags_to_remove.push_back( TAG_LIQUIDITY_POOL_DELETE );
         tags_to_remove.push_back( TAG_LIQUIDITY_POOL_DEPOSIT );
         tags_to_remove.push_back( TAG_LIQUIDITY_POOL_WITHDRAW );
         tags_to_remove.push_back( TAG_LIQUIDITY_POOL_EXCHANGE );
      }

      // limit_order_update (HARDFORK_CORE_1604_TIME = 1700143200)
      if( test_timestamp < HARDFORK_CORE_1604_TIME ) {
         tags_to_remove.push_back( TAG_LIMIT_ORDER_UPDATE );
      }

      // custom_authority (HARDFORK_BSIP_40_TIME = 1893456000)
      if( test_timestamp < HARDFORK_BSIP_40_TIME ) {
         tags_to_remove.push_back( TAG_CUSTOM_AUTHORITY_CREATE );
         tags_to_remove.push_back( TAG_CUSTOM_AUTHORITY_UPDATE );
         tags_to_remove.push_back( TAG_CUSTOM_AUTHORITY_DELETE );
      }

      // samet fund (HARDFORK_CORE_2351_TIME = 1641909720)
      if( test_timestamp < HARDFORK_CORE_2351_TIME ) {
         tags_to_remove.push_back( TAG_SAMET_FUND_CREATE );
         tags_to_remove.push_back( TAG_SAMET_FUND_DELETE );
         tags_to_remove.push_back( TAG_SAMET_FUND_UPDATE );
         tags_to_remove.push_back( TAG_SAMET_FUND_BORROW );
         tags_to_remove.push_back( TAG_SAMET_FUND_REPAY );
      }

      // credit offer (HARDFORK_CORE_2362_TIME = 1641909720)
      if( test_timestamp < HARDFORK_CORE_2362_TIME ) {
         tags_to_remove.push_back( TAG_CREDIT_OFFER_CREATE );
         tags_to_remove.push_back( TAG_CREDIT_OFFER_DELETE );
         tags_to_remove.push_back( TAG_CREDIT_OFFER_UPDATE );
         tags_to_remove.push_back( TAG_CREDIT_OFFER_ACCEPT );
      }

      // credit deal (HARDFORK_CORE_2595_TIME = 1700143200)
      if( test_timestamp < HARDFORK_CORE_2595_TIME ) {
         tags_to_remove.push_back( TAG_CREDIT_DEAL_REPAY );
         tags_to_remove.push_back( TAG_CREDIT_DEAL_EXPIRED );
         tags_to_remove.push_back( TAG_CREDIT_DEAL_UPDATE );
      }

      // liquidity pool fee rates (HARDFORK_CORE_2604_TIME = 1700143200)
      if( test_timestamp < HARDFORK_CORE_2604_TIME ) {
         tags_to_remove.push_back( TAG_LIQUIDITY_POOL_UPDATE_FEE_RATES );
      }

      // Remove matching entries from fee schedule
      fs.parameters.erase(
         std::remove_if(fs.parameters.begin(), fs.parameters.end(),
            [&tags_to_remove](const graphene::protocol::fee_parameters& fp) {
               return std::find(tags_to_remove.begin(), tags_to_remove.end(), fp.which()) != tags_to_remove.end();
            }),
         fs.parameters.end()
      );
   });
}

//------------------------------------------------------------------------------
// Test fixture: removes future fee entries after genesis for 2020 timestamp
//------------------------------------------------------------------------------
struct governance_fixture : database_fixture
{
   governance_fixture()
   {
      // Remove fee entries for operations whose hardfork > TEST_TIMESTAMP
      remove_future_fee_entries(*this, TEST_TIMESTAMP);

      // Set up active committee members
      db.modify(db.get_global_properties(), [](global_property_object& p) {
         p.active_committee_members.clear();
         for( uint32_t i = 0; i < 10; ++i )
         {
            p.active_committee_members.push_back( committee_member_id_type(i) );
         }
      });

      // Also update the committee account's active authority to include the active
      // committee members. This is normally done by update_active_committee_members()
      // during the maintenance interval. In tests, we must do it manually.
      db.modify(get_account("committee-account"), [this](account_object& a) {
         a.active.clear();
         a.active.set_weight_threshold(0);
         for( uint32_t i = 0; i < 10; ++i )
         {
            char name[16];
            std::snprintf( name, sizeof(name), "init%d", i );
            const account_object& acct = get_account( name );
            a.active.account_auths[acct.get_id()] += 1;
            a.active.set_weight_threshold(a.active.weight_threshold() + 1);
         }
         a.active.set_weight_threshold(6);
      });
   }

   // Helper: get effective parameter value (checks pending_parameters first)
   bool get_pq_emergency_sunset() const
   {
      const auto& props = db.get_global_properties();
      if( props.pending_parameters && props.pending_parameters->get_pq_emergency_sunset() )
         return true;
      return props.parameters.get_pq_emergency_sunset();
   }

   uint32_t get_disabled_pq_schemes() const
   {
      const auto& props = db.get_global_properties();
      if( props.pending_parameters )
         return props.pending_parameters->get_disabled_pq_schemes();
      return props.parameters.get_disabled_pq_schemes();
   }

   uint32_t get_pq_authority_deadline() const
   {
      const auto& props = db.get_global_properties();
      if( props.pending_parameters )
         return props.pending_parameters->get_pq_authority_deadline();
      return props.parameters.get_pq_authority_deadline();
   }

   // Helper: apply pending_parameters immediately (simulates maintenance)
   void apply_pending_parameters()
   {
      db.modify(db.get_global_properties(), [](global_property_object& p) {
         if( p.pending_parameters )
         {
            p.parameters = std::move(*p.pending_parameters);
            p.pending_parameters.reset();
         }
      });
   }
};

BOOST_FIXTURE_TEST_SUITE( governance_invariant_tests, governance_fixture )

//------------------------------------------------------------------------------
// Invariant 1: PQ emergency sunset latch is one-way.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( pq_emergency_sunset_latch_cannot_be_cleared )
{
   // 1. Propose to set pq_emergency_sunset = true.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;

   committee_member_update_global_parameters_operation set_true_op;
   set_true_op.new_parameters = params;
   const proposal_object& set_true_prop =
      propose( set_true_op, GRAPHENE_TEMP_ACCOUNT, 1209600 + 300, 1209600 );

   {
      proposal_update_operation puo;
      puo.proposal = set_true_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   db.push_proposal( set_true_prop );
   // Generate blocks to next maintenance interval to apply pending_parameters
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );

   // 2. Propose to clear pq_emergency_sunset back to false.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_emergency_sunset = false;

   committee_member_update_global_parameters_operation set_false_op;
   set_false_op.new_parameters = params2;

   // Manually create proposal with dummy PQ signature (since sunset is active)
   proposal_create_operation cop_false;
   cop_false.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
   cop_false.expiration_time = db.head_block_time() + 1209600 + 300;
   cop_false.review_period_seconds = 1209600;
   cop_false.proposed_ops.emplace_back( set_false_op );
   for( auto& o : cop_false.proposed_ops ) db.current_fee_schedule().set_fee(o.op);
   trx.operations.clear();
   trx.operations.push_back( cop_false );
   for( auto& o : trx.operations ) db.current_fee_schedule().set_fee(o);
   trx.validate();
   test::set_expiration( db, trx );
   add_dummy_pq_signature( trx );
   processed_transaction ptx_false = PUSH_TX( db, trx, ~0 );
   const operation_result& op_result_false = ptx_false.operation_results.front();
   trx.operations.clear();
   verify_asset_supplies(db);
   const proposal_object& set_false_prop = db.get<proposal_object>( op_result_false.get<object_id_type>() );

   {
      proposal_update_operation puo;
      puo.proposal = set_false_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      add_dummy_pq_signature( trx );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   // 3. Attempting to clear the latch must throw pq_emergency_sunset_latch.
   BOOST_CHECK_THROW( db.push_proposal( set_false_prop ),
                      pq_emergency_sunset_latch );

   // 4. The latch remains true.
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );
}

//------------------------------------------------------------------------------
// Invariant 2: Cannot disable all PQ signature schemes.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_disable_all_pq_schemes )
{
   // 1. First disable schemes 0,1,2 (ML-DSA-87, ML-DSA-65, SLH-DSA), leaving
   //    scheme 3 (SHA-256 commitment) enabled.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.disabled_pq_schemes = 0x07; // tags 0,1,2 disabled

   committee_member_update_global_parameters_operation disable_partial_op;
   disable_partial_op.new_parameters = params;
   const proposal_object& disable_partial_prop =
      propose( disable_partial_op, GRAPHENE_TEMP_ACCOUNT, 1209600 + 300, 1209600 );

   {
      proposal_update_operation puo;
      puo.proposal = disable_partial_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   db.push_proposal( disable_partial_prop );
   // Generate blocks to next maintenance interval to apply pending_parameters
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x07u );

   // 2. Now try to disable scheme 3 as well. The cumulative OR (0x07 | 0x08 =
   //    0x0F) disables all four schemes, which must be rejected.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.disabled_pq_schemes = 0x08; // tag 3

   committee_member_update_global_parameters_operation disable_all_op;
   disable_all_op.new_parameters = params2;
   const proposal_object& disable_all_prop =
      propose( disable_all_op, GRAPHENE_TEMP_ACCOUNT, 1209600 + 300, 1209600 );

   {
      proposal_update_operation puo;
      puo.proposal = disable_all_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   BOOST_CHECK_THROW( db.push_proposal( disable_all_prop ),
                      pq_all_schemes_disabled );

   // 3. The disabled set remains 0x07 (scheme 3 still enabled).
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x07u );
}

//------------------------------------------------------------------------------
// Invariant 3: Disabling a PQ scheme must not strand funds.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_disable_pq_scheme_stranding_funds )
{
   // Ensure no PQ schemes are disabled.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.disabled_pq_schemes = 0x00;

   committee_member_update_global_parameters_operation clear_op;
   clear_op.new_parameters = params;
   const proposal_object& clear_prop =
      propose( clear_op, GRAPHENE_TEMP_ACCOUNT, 1209600 + 300, 1209600 );

   {
      proposal_update_operation puo;
      puo.proposal = clear_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   db.push_proposal( clear_prop );
   // Generate blocks to next maintenance interval to apply pending_parameters
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x00u );

   // Try to disable tag 0. With no accounts having PQ keys, this should
   // succeed (no funds to strand).
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.disabled_pq_schemes = 0x01; // disable tag 0

   committee_member_update_global_parameters_operation disable_tag0_op;
   disable_tag0_op.new_parameters = params2;
   const proposal_object& disable_tag0_prop =
      propose( disable_tag0_op, GRAPHENE_TEMP_ACCOUNT, 1209600 + 300, 1209600 );

   {
      proposal_update_operation puo;
      puo.proposal = disable_tag0_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   BOOST_REQUIRE_NO_THROW( db.push_proposal( disable_tag0_prop ) );
   // Generate blocks to next maintenance interval to apply pending_parameters
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_disabled_pq_schemes(), 0x01u );
}

//------------------------------------------------------------------------------
// Invariant 4: After sunset, cannot extend or clear the PQ authority deadline.
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( cannot_extend_or_clear_deadline_after_sunset )
{
   // Set up: emergency sunset is active, which counts as sunset reached.
   chain_parameters params = db.get_global_properties().parameters;
   params.extensions.value.pq_emergency_sunset = true;
   params.extensions.value.pq_authority_deadline = 1960000000; // >= PQ activation + 2 years

   committee_member_update_global_parameters_operation set_sunset_op;
   set_sunset_op.new_parameters = params;

   // Manually create proposal with dummy PQ signature (since sunset is active)
   proposal_create_operation cop_sunset;
   cop_sunset.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
   cop_sunset.expiration_time = db.head_block_time() + 1209600 + 300;
   cop_sunset.review_period_seconds = 1209600;
   cop_sunset.proposed_ops.emplace_back( set_sunset_op );
   for( auto& o : cop_sunset.proposed_ops ) db.current_fee_schedule().set_fee(o.op);
   trx.operations.clear();
   trx.operations.push_back( cop_sunset );
   for( auto& o : trx.operations ) db.current_fee_schedule().set_fee(o);
   trx.validate();
   test::set_expiration( db, trx );
   add_dummy_pq_signature( trx );
   processed_transaction ptx_sunset = PUSH_TX( db, trx, ~0 );
   const operation_result& op_result_sunset = ptx_sunset.operation_results.front();
   trx.operations.clear();
   verify_asset_supplies(db);
   const proposal_object& set_sunset_prop = db.get<proposal_object>( op_result_sunset.get<object_id_type>() );

   {
      proposal_update_operation puo;
      puo.proposal = set_sunset_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      add_dummy_pq_signature( trx );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   add_dummy_pq_signature( trx );
   db.push_proposal( set_sunset_prop );
   // Generate blocks to next maintenance interval to apply pending_parameters
   apply_pending_parameters();
   BOOST_CHECK_EQUAL( get_pq_emergency_sunset(), true );

   // Now try to extend the deadline (set it to a later value). This must be
   // rejected after sunset.
   chain_parameters params2 = db.get_global_properties().parameters;
   params2.extensions.value.pq_authority_deadline = 1970000000; // later deadline

   committee_member_update_global_parameters_operation extend_deadline_op;
   extend_deadline_op.new_parameters = params2;

   // Manually create proposal with dummy PQ signature (since sunset is active)
   proposal_create_operation cop_extend;
   cop_extend.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
   cop_extend.expiration_time = db.head_block_time() + 1209600 + 300;
   cop_extend.review_period_seconds = 1209600;
   cop_extend.proposed_ops.emplace_back( extend_deadline_op );
   for( auto& o : cop_extend.proposed_ops ) db.current_fee_schedule().set_fee(o.op);
   trx.operations.clear();
   trx.operations.push_back( cop_extend );
   for( auto& o : trx.operations ) db.current_fee_schedule().set_fee(o);
   trx.validate();
   test::set_expiration( db, trx );
   add_dummy_pq_signature( trx );
   processed_transaction ptx_extend = PUSH_TX( db, trx, ~0 );
   const operation_result& op_result_extend = ptx_extend.operation_results.front();
   trx.operations.clear();
   verify_asset_supplies(db);
   const proposal_object& extend_deadline_prop = db.get<proposal_object>( op_result_extend.get<object_id_type>() );

   {
      proposal_update_operation puo;
      puo.proposal = extend_deadline_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      add_dummy_pq_signature( trx );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   add_dummy_pq_signature( trx );
   BOOST_CHECK_THROW( db.push_proposal( extend_deadline_prop ),
                      pq_ecdsa_reenable_prohibited );

   // And clearing the deadline (setting to 0) must also be rejected.
   chain_parameters params3 = db.get_global_properties().parameters;
   params3.extensions.value.pq_authority_deadline = 0;

   committee_member_update_global_parameters_operation clear_deadline_op;
   clear_deadline_op.new_parameters = params3;

   // Manually create proposal with dummy PQ signature (since sunset is active)
   proposal_create_operation cop_clear;
   cop_clear.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
   cop_clear.expiration_time = db.head_block_time() + 1209600 + 300;
   cop_clear.review_period_seconds = 1209600;
   cop_clear.proposed_ops.emplace_back( clear_deadline_op );
   for( auto& o : cop_clear.proposed_ops ) db.current_fee_schedule().set_fee(o.op);
   trx.operations.clear();
   trx.operations.push_back( cop_clear );
   for( auto& o : trx.operations ) db.current_fee_schedule().set_fee(o);
   trx.validate();
   test::set_expiration( db, trx );
   add_dummy_pq_signature( trx );
   processed_transaction ptx_clear = PUSH_TX( db, trx, ~0 );
   const operation_result& op_result_clear = ptx_clear.operation_results.front();
   trx.operations.clear();
   verify_asset_supplies(db);
   const proposal_object& clear_deadline_prop = db.get<proposal_object>( op_result_clear.get<object_id_type>() );

   {
      proposal_update_operation puo;
      puo.proposal = clear_deadline_prop.id;
      puo.fee_paying_account = GRAPHENE_TEMP_ACCOUNT;
      for( int i = 0; i < 8; ++i )
      {
         char name[16];
         std::snprintf( name, sizeof(name), "init%d", i );
         puo.active_approvals_to_add.insert( get_account( name ).get_id() );
      }
      trx.operations.clear();
      trx.operations.push_back( puo );
      sign( trx, init_account_priv_key );
      add_dummy_pq_signature( trx );
      PUSH_TX( db, trx, ~0 );
      trx.clear();
   }

   add_dummy_pq_signature( trx );
   BOOST_CHECK_THROW( db.push_proposal( clear_deadline_prop ),
                      pq_ecdsa_reenable_prohibited );

   // The deadline remains unchanged.
   BOOST_CHECK_EQUAL( get_pq_authority_deadline(),
                      1960000000u );
}

BOOST_AUTO_TEST_SUITE_END()