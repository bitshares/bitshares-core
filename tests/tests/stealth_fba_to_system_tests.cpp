/*
 * Copyright (c) 2026 Contributors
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

#include <graphene/chain/database.hpp>
#include <graphene/chain/hardfork.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/budget_record_object.hpp>
#include <graphene/chain/fba_object.hpp>
#include <graphene/chain/fba_accumulator_id.hpp>

#include <graphene/protocol/confidential.hpp>
#include <graphene/protocol/buyback.hpp>

#include <graphene/db/simple_index.hpp>

#include "../common/database_fixture.hpp"

using namespace graphene::chain;
using namespace graphene::chain::test;
using namespace graphene::protocol;

BOOST_FIXTURE_TEST_SUITE( stealth_fba_to_system_tests, database_fixture )

namespace {

const share_type confidential_fee = 1000;

share_type pending_core_fees( const database& db, account_id_type account )
{
   const account_statistics_object& stats = account(db).statistics(db);
   return stats.pending_fees + stats.pending_vested_fees;
}

share_type accumulated_fba( const database& db, uint64_t fba_id )
{
   return fba_accumulator_id_type( fba_id )(db).accumulated_fba_fees;
}

bool designated_asset_set( const database& db, uint64_t fba_id )
{
   return fba_accumulator_id_type( fba_id )(db).designated_asset.valid();
}

share_type core_supply( const database& db )
{
   return asset_id_type()(db).dynamic_asset_data_id(db).current_supply;
}

share_type latest_budget_supply_delta( const database& db )
{
   const auto& idx = db.get_index_type< simple_index< budget_record_object > >();
   const budget_record_object* latest = nullptr;
   for( const budget_record_object& rec : idx )
   {
      if( latest == nullptr || rec.id > latest->id )
         latest = &rec;
   }
   BOOST_REQUIRE( latest != nullptr );
   return latest->record.supply_delta;
}

} // namespace

BOOST_AUTO_TEST_CASE( stealth_fba_fees_return_to_system )
{ try {
   ACTORS( (alice)(bob)(chloe)(izzy)(philbin)(tom)(nathan) );
   upgrade_to_lifetime_member( philbin_id );

   generate_blocks( HARDFORK_563_TIME );
   BOOST_REQUIRE( db.head_block_time() < HARDFORK_STEALTH_FBA_TO_SYSTEM_TIME );

   asset_id_type stealth_id = create_user_issued_asset( "STEALTH", izzy_id(db),
      disable_confidential | transfer_restricted | override_authority | white_list | charge_market_fee ).get_id();

   {
      asset_update_operation update_op;
      update_op.issuer = izzy_id;
      update_op.asset_to_update = stealth_id;
      asset_options new_options = stealth_id(db).options;
      new_options.issuer_permissions = charge_market_fee;
      new_options.flags = disable_confidential | transfer_restricted | override_authority | white_list | charge_market_fee;
      new_options.core_exchange_rate = price( asset( 1, stealth_id ), asset( 1, asset_id_type() ) );
      update_op.new_options = new_options;
      signed_transaction tx;
      tx.operations.push_back( update_op );
      set_expiration( db, tx );
      sign( tx, izzy_private_key );
      PUSH_TX( db, tx );
   }
   {
      asset_update_operation update_op;
      update_op.issuer = izzy_id;
      update_op.asset_to_update = stealth_id;
      update_op.new_issuer = tom_id;
      update_op.new_options = stealth_id(db).options;
      signed_transaction tx;
      tx.operations.push_back( update_op );
      set_expiration( db, tx );
      sign( tx, izzy_private_key );
      PUSH_TX( db, tx );
   }
   {
      asset_update_operation update_op;
      update_op.issuer = tom_id;
      update_op.asset_to_update = stealth_id;
      asset_options new_options = stealth_id(db).options;
      new_options.issuer_permissions = new_options.flags | charge_market_fee;
      update_op.new_options = new_options;
      signed_transaction tx;
      tx.operations.push_back( update_op );

      new_options.issuer_permissions = charge_market_fee;
      new_options.flags = charge_market_fee;
      update_op.new_options = new_options;
      tx.operations.push_back( update_op );

      set_expiration( db, tx );
      sign( tx, tom_private_key );
      PUSH_TX( db, tx );
   }

   account_id_type rex_id;
   {
      buyback_account_options bbo;
      bbo.asset_to_buy = stealth_id;
      bbo.asset_to_buy_issuer = tom_id;
      bbo.markets.emplace( asset_id_type() );
      account_create_operation create_op = make_account( "rex" );
      create_op.registrar = philbin_id;
      create_op.extensions.value.buyback_options = bbo;
      create_op.owner = authority::null_authority();
      create_op.active = authority::null_authority();

      signed_transaction tx;
      tx.operations.push_back( create_op );
      set_expiration( db, tx );
      sign( tx, philbin_private_key );
      sign( tx, tom_private_key );
      processed_transaction ptx = PUSH_TX( db, tx );
      rex_id = ptx.operation_results.back().get<object_id_type>();
   }

   issue_uia( alice_id, asset( 1000, stealth_id ) );
   issue_uia( bob_id, asset( 1000, stealth_id ) );

   {
      top_holders_special_authority top2;
      top2.num_top_holders = 2;
      top2.asset = stealth_id;

      account_update_operation op;
      op.account = tom_id;
      op.extensions.value.active_special_authority = top2;
      op.extensions.value.owner_special_authority = top2;

      signed_transaction tx;
      tx.operations.push_back( op );
      set_expiration( db, tx );
      sign( tx, tom_private_key );
      PUSH_TX( db, tx );
   }

   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   BOOST_REQUIRE( stealth_id(db).buyback_account.valid() );
   BOOST_CHECK( *stealth_id(db).buyback_account == rex_id );

   auto set_fba_asset = [&]( uint64_t fba_acc_id )
   {
      db.modify( fba_accumulator_id_type( fba_acc_id )(db), [&]( fba_accumulator_object& fba )
      {
         fba.designated_asset = stealth_id;
      } );
   };
   set_fba_asset( fba_accumulator_id_transfer_to_blind );
   set_fba_asset( fba_accumulator_id_blind_transfer );
   set_fba_asset( fba_accumulator_id_transfer_from_blind );
   BOOST_REQUIRE( fba_accumulator_id_type( fba_accumulator_id_transfer_to_blind )(db).is_configured( db ) );
   BOOST_REQUIRE( fba_accumulator_id_type( fba_accumulator_id_blind_transfer )(db).is_configured( db ) );
   BOOST_REQUIRE( fba_accumulator_id_type( fba_accumulator_id_transfer_from_blind )(db).is_configured( db ) );

   {
      transfer_to_blind_operation::fee_params_t to_blind_fee;
      to_blind_fee.fee = confidential_fee.value;
      to_blind_fee.price_per_output = 0;
      blind_transfer_operation::fee_params_t blind_fee;
      blind_fee.fee = confidential_fee.value;
      blind_fee.price_per_output = 0;
      transfer_from_blind_operation::fee_params_t from_blind_fee;
      from_blind_fee.fee = confidential_fee.value;
      change_fees( { to_blind_fee, blind_fee, from_blind_fee } );
   }

   transfer( account_id_type()(db), chloe_id(db), asset( 10000000 ) );

   auto make_output = []( const fc::ecc::private_key& key, const fc::sha256& blind, int64_t amount )
   {
      blind_output out;
      out.owner = authority( 1, public_key_type( key.get_public_key() ), 1 );
      out.commitment = fc::ecc::blind( blind, amount );
      fc::sha256 nonce = fc::sha256::hash( blind.str() + "-nonce" );
      out.range_proof = fc::ecc::range_proof_sign( 0, out.commitment, blind, nonce, 0, 0, amount );
      return out;
   };

   // One transfer_to_blind (two outputs), one blind_transfer, one transfer_from_blind.
   // Each pays confidential_fee in core.
   auto run_three_confidential_ops = [&]( const std::string& tag )
   {
      fc::ecc::private_key key_a = fc::ecc::private_key::regenerate( fc::sha256::hash( tag + "-a" ) );
      fc::ecc::private_key key_b = fc::ecc::private_key::regenerate( fc::sha256::hash( tag + "-b" ) );
      fc::sha256 blind_a = fc::sha256::hash( tag + "-blind-a" );
      fc::sha256 blind_b = fc::sha256::hash( tag + "-blind-b" );
      const int64_t amount_a = 4000;
      const int64_t amount_b = 6000;

      blind_output out_a = make_output( key_a, blind_a, amount_a );
      blind_output out_b = make_output( key_b, blind_b, amount_b );

      {
         transfer_to_blind_operation op;
         op.fee = asset( confidential_fee );
         op.amount = asset( amount_a + amount_b );
         op.from = chloe_id;
         op.blinding_factor = fc::ecc::blind_sum( { blind_a, blind_b }, 2 );
         op.outputs = { out_a, out_b };
         if( op.outputs[0].commitment > op.outputs[1].commitment )
            std::swap( op.outputs[0], op.outputs[1] );

         signed_transaction tx;
         tx.operations.push_back( op );
         set_expiration( db, tx );
         sign( tx, chloe_private_key );
         PUSH_TX( db, tx );
      }

      // Spend output A with blind_transfer. Reuse blind_a so the commitment difference is the fee.
      {
         const int64_t out_amount = amount_a - confidential_fee.value;
         BOOST_REQUIRE_GT( out_amount, 0 );
         fc::ecc::private_key out_key = fc::ecc::private_key::regenerate( fc::sha256::hash( tag + "-bt" ) );
         blind_output out = make_output( out_key, blind_a, out_amount );

         blind_transfer_operation op;
         op.fee = asset( confidential_fee );
         op.inputs.push_back( { out_a.commitment, out_a.owner } );
         op.outputs = { out };

         signed_transaction tx;
         tx.operations.push_back( op );
         set_expiration( db, tx );
         sign( tx, key_a );
         PUSH_TX( db, tx );
      }

      // Spend output B with transfer_from_blind. blinding_factor is the input blinding factor.
      {
         const int64_t public_amount = amount_b - confidential_fee.value;
         BOOST_REQUIRE_GT( public_amount, 0 );
         transfer_from_blind_operation op;
         op.fee = asset( confidential_fee );
         op.to = nathan_id;
         op.amount = asset( public_amount );
         op.blinding_factor = blind_b;
         op.inputs.push_back( { out_b.commitment, out_b.owner } );

         signed_transaction tx;
         tx.operations.push_back( op );
         set_expiration( db, tx );
         sign( tx, key_b );
         PUSH_TX( db, tx );
      }
   };

   // Pre-hardfork: fees accumulate in the FBA pools, not in account pending fees.
   const share_type chloe_pending_before = pending_core_fees( db, chloe_id );
   const share_type temp_pending_before = pending_core_fees( db, GRAPHENE_TEMP_ACCOUNT );
   run_three_confidential_ops( "pre" );
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_to_blind ).value == confidential_fee.value);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_blind_transfer ).value == confidential_fee.value);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_from_blind ).value == confidential_fee.value);
   BOOST_CHECK(pending_core_fees( db, chloe_id ).value == chloe_pending_before.value);
   BOOST_CHECK(pending_core_fees( db, GRAPHENE_TEMP_ACCOUNT ).value == temp_pending_before.value);

   // Pre-hardfork maintenance splits each pool 20% network / 60% buyback / 20% issuer.
   const share_type buyback_before = get_balance( rex_id, asset_id_type() );
   const share_type issuer_before = get_balance( tom_id, asset_id_type() );
   const share_type supply_before_split = core_supply( db );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   const share_type split_budget_delta = latest_budget_supply_delta( db );
   const share_type supply_after_split = core_supply( db );

   BOOST_CHECK( designated_asset_set( db, fba_accumulator_id_transfer_to_blind ) );
   BOOST_CHECK( designated_asset_set( db, fba_accumulator_id_blind_transfer ) );
   BOOST_CHECK( designated_asset_set( db, fba_accumulator_id_transfer_from_blind ) );
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_to_blind ).value == 0);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_blind_transfer ).value == 0);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_from_blind ).value == 0);

   const share_type per_pool_buyback = confidential_fee * 60 / 100;
   const share_type per_pool_issuer = confidential_fee * 20 / 100;
   const share_type per_pool_network = confidential_fee - per_pool_buyback - per_pool_issuer;
   BOOST_CHECK(get_balance( rex_id, asset_id_type() ) - buyback_before.value == ( per_pool_buyback * 3 ).value);
   BOOST_CHECK(get_balance( tom_id, asset_id_type() ) - issuer_before.value == ( per_pool_issuer * 3 ).value);
   BOOST_CHECK(( supply_after_split - supply_before_split - split_budget_delta ).value == -( per_pool_network * 3 ).value);

   // Accumulate another round, then activate the hardfork at the following maintenance.
   run_three_confidential_ops( "residual" );
   BOOST_REQUIRE(accumulated_fba( db, fba_accumulator_id_transfer_to_blind ).value == confidential_fee.value);
   BOOST_REQUIRE(accumulated_fba( db, fba_accumulator_id_blind_transfer ).value == confidential_fee.value);
   BOOST_REQUIRE(accumulated_fba( db, fba_accumulator_id_transfer_from_blind ).value == confidential_fee.value);

   const share_type buyback_before_hf = get_balance( rex_id, asset_id_type() );
   const share_type issuer_before_hf = get_balance( tom_id, asset_id_type() );
   const share_type supply_before_hf = core_supply( db );
   const share_type residual_total = confidential_fee * 3;

   generate_blocks( HARDFORK_STEALTH_FBA_TO_SYSTEM_TIME );
   // The timestamp jump applies maintenance on the landing block when it is due.
   // If the designation is still present, the landing block was not a maintenance block.
   if( designated_asset_set( db, fba_accumulator_id_transfer_to_blind ) )
      generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );

   BOOST_REQUIRE( db.head_block_time() >= HARDFORK_STEALTH_FBA_TO_SYSTEM_TIME );
   BOOST_CHECK( !designated_asset_set( db, fba_accumulator_id_transfer_to_blind ) );
   BOOST_CHECK( !designated_asset_set( db, fba_accumulator_id_blind_transfer ) );
   BOOST_CHECK( !designated_asset_set( db, fba_accumulator_id_transfer_from_blind ) );
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_to_blind ).value == 0);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_blind_transfer ).value == 0);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_from_blind ).value == 0);

   // Residual FBA fees are not paid to the STEALTH buyback account or issuer.
   BOOST_CHECK(get_balance( rex_id, asset_id_type() ) == buyback_before_hf.value);
   BOOST_CHECK(get_balance( tom_id, asset_id_type() ) == issuer_before_hf.value);

   // They reduce current_supply in full, after removing the budget's own supply change.
   const share_type hf_budget_delta = latest_budget_supply_delta( db );
   BOOST_CHECK(( core_supply( db ) - supply_before_hf - hf_budget_delta ).value == -residual_total.value);

   // After CORE-1573, range proofs can exceed the default maximum transaction size.
   // Raise the limit so the post-hardfork confidential operations can be applied.
   db.modify( db.get_global_properties(), []( global_property_object& p ) {
      p.parameters.maximum_transaction_size = 1024 * 1024;
   } );

   // Post-hardfork: all three operations use normal pay_fee().
   const share_type chloe_pending_mid = pending_core_fees( db, chloe_id );
   const share_type temp_pending_mid = pending_core_fees( db, GRAPHENE_TEMP_ACCOUNT );
   run_three_confidential_ops( "post" );
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_to_blind ).value == 0);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_blind_transfer ).value == 0);
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_transfer_from_blind ).value == 0);
   // transfer_to_blind is paid by the sending account.
   BOOST_CHECK(( pending_core_fees( db, chloe_id ) - chloe_pending_mid ).value == confidential_fee.value);
   // blind_transfer and transfer_from_blind are paid by GRAPHENE_TEMP_ACCOUNT (1.2.4).
   BOOST_CHECK(( pending_core_fees( db, GRAPHENE_TEMP_ACCOUNT ) - temp_pending_mid ).value == ( confidential_fee * 2 ).value);

   // Next maintenance distributes those pending fees. Cashback owed to the temp account
   // is redirected to the reserve pool, and the temp account balance does not receive it.
   const share_type temp_balance_before_maint = get_balance( GRAPHENE_TEMP_ACCOUNT, asset_id_type() );
   generate_blocks( db.get_dynamic_global_properties().next_maintenance_time );
   BOOST_CHECK(get_balance( GRAPHENE_TEMP_ACCOUNT, asset_id_type() ) == temp_balance_before_maint);
   BOOST_CHECK(pending_core_fees( db, GRAPHENE_TEMP_ACCOUNT ).value == 0);
   BOOST_CHECK( !designated_asset_set( db, fba_accumulator_id_transfer_to_blind ) );
   BOOST_CHECK(accumulated_fba( db, fba_accumulator_id_blind_transfer ).value == 0);
} FC_LOG_AND_RETHROW() }

BOOST_AUTO_TEST_SUITE_END()
