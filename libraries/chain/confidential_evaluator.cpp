/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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
#include <graphene/chain/exceptions.hpp>
#include <graphene/protocol/config.hpp>
#include <graphene/protocol/confidential.hpp>
#include <graphene/chain/confidential_evaluator.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/fba_accumulator_id.hpp>
#include <graphene/chain/hardfork.hpp>

namespace graphene { namespace chain {

void_result transfer_to_blind_evaluator::do_evaluate( const transfer_to_blind_operation& o )
{ try {
   const auto& d = db();

   // R4-PM-07: Blind ops are allowed during the BSIP-141 exit window (from the
   // committee vote that set disable_confidential until vote time + pq_exit_window_seconds).
   // After the window elapses, new blind/CA operations are refused.
   const auto& chain_params = d.get_global_properties().parameters;
   if( chain_params.get_disabled_pq_schemes() & 0x40u )
   {
      auto exit_window_seconds = chain_params.get_pq_exit_window_seconds();
      auto disabled_time = chain_params.get_pq_confidential_disabled_time();
      fc::time_point_sec disabled_tp =
         disabled_time != 0 ? fc::time_point_sec(disabled_time) : HARDFORK_BTS_PQ_1_TIME;
      auto exit_window_end = disabled_tp + fc::seconds(exit_window_seconds);
      if( disabled_time != 0 && d.head_block_time() >= exit_window_end )
         FC_THROW_EXCEPTION( fc::exception, "New blind/CA operations disabled after exit window elapsed" );
   }

   const auto& atype = o.amount.asset_id(db()); 
   FC_ASSERT( atype.allow_confidential() );
   FC_ASSERT( !atype.is_transfer_restricted() );
   FC_ASSERT( !(atype.options.flags & white_list) );

   for( const auto& out : o.outputs )
   {
      for( const auto& a : out.owner.account_auths )
         a.first(d); // verify all accounts exist and are valid
   }
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }


void_result transfer_to_blind_evaluator::do_apply( const transfer_to_blind_operation& o ) 
{ try {
   db().adjust_balance( o.from, -o.amount ); 

   const auto& add = o.amount.asset_id(db()).dynamic_asset_data_id(db());  // verify fee is a legit asset 
   db().modify( add, [&]( asset_dynamic_data_object& obj ){
      obj.confidential_supply += o.amount.amount;
      FC_ASSERT( obj.confidential_supply >= 0 );
   });
   for( const auto& out : o.outputs )
   {
      db().create<blinded_balance_object>( [&]( blinded_balance_object& obj ){
          obj.asset_id   = o.amount.asset_id;
          obj.owner      = out.owner;
          obj.commitment = out.commitment;
      });
   }
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void transfer_to_blind_evaluator::pay_fee()
{
   if( db().head_block_time() >= HARDFORK_563_TIME )
      pay_fba_fee( fba_accumulator_id_transfer_to_blind );
   else
      generic_evaluator::pay_fee();
}

void_result transfer_from_blind_evaluator::do_evaluate( const transfer_from_blind_operation& o )
{ try {
   const auto& d = db();

   // R4-PM-07: Blind ops allowed during BSIP-141 exit window; refused after window elapses.
   const auto& chain_params = d.get_global_properties().parameters;
   if( chain_params.get_disabled_pq_schemes() & 0x40u )
   {
      auto exit_window_seconds = chain_params.get_pq_exit_window_seconds();
      auto disabled_time = chain_params.get_pq_confidential_disabled_time();
      fc::time_point_sec disabled_tp =
         disabled_time != 0 ? fc::time_point_sec(disabled_time) : HARDFORK_BTS_PQ_1_TIME;
      auto exit_window_end = disabled_tp + fc::seconds(exit_window_seconds);
      if( disabled_time != 0 && d.head_block_time() >= exit_window_end )
         FC_THROW_EXCEPTION( fc::exception, "New blind/CA operations disabled after exit window elapsed" );
   }

   o.fee.asset_id(d);  // verify fee is a legit asset 
   const auto& bbi = d.get_index_type<blinded_balance_index>();
   const auto& cidx = bbi.indices().get<by_commitment>();
   for( const auto& in : o.inputs )
   {
      auto itr = cidx.find( in.commitment );
      FC_ASSERT( itr != cidx.end() );
      FC_ASSERT( itr->asset_id == o.fee.asset_id );
      FC_ASSERT( itr->owner == in.owner );
   }
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result transfer_from_blind_evaluator::do_apply( const transfer_from_blind_operation& o ) 
{ try {
   db().adjust_balance( o.fee_payer(), o.fee ); 
   db().adjust_balance( o.to, o.amount ); 
   const auto& bbi = db().get_index_type<blinded_balance_index>();
   const auto& cidx = bbi.indices().get<by_commitment>();
   for( const auto& in : o.inputs )
   {
      auto itr = cidx.find( in.commitment );
      FC_ASSERT( itr != cidx.end() );
      db().remove( *itr );
   }
   const auto& add = o.amount.asset_id(db()).dynamic_asset_data_id(db());  // verify fee is a legit asset 
   db().modify( add, [&]( asset_dynamic_data_object& obj ){
      obj.confidential_supply -= o.amount.amount + o.fee.amount;
      FC_ASSERT( obj.confidential_supply >= 0 );
   });
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void transfer_from_blind_evaluator::pay_fee()
{
   if( db().head_block_time() >= HARDFORK_563_TIME )
      pay_fba_fee( fba_accumulator_id_transfer_from_blind );
   else
      generic_evaluator::pay_fee();
}

void_result blind_transfer_evaluator::do_evaluate( const blind_transfer_operation& o )
{ try {
   const auto& d = db();

   // R4-PM-07: Blind ops allowed during BSIP-141 exit window; refused after window elapses.
   const auto& chain_params = d.get_global_properties().parameters;
   if( chain_params.get_disabled_pq_schemes() & 0x40u )
   {
      auto exit_window_seconds = chain_params.get_pq_exit_window_seconds();
      auto disabled_time = chain_params.get_pq_confidential_disabled_time();
      fc::time_point_sec disabled_tp =
         disabled_time != 0 ? fc::time_point_sec(disabled_time) : HARDFORK_BTS_PQ_1_TIME;
      auto exit_window_end = disabled_tp + fc::seconds(exit_window_seconds);
      if( disabled_time != 0 && d.head_block_time() >= exit_window_end )
         FC_THROW_EXCEPTION( fc::exception, "New blind/CA operations disabled after exit window elapsed" );
   }

   o.fee.asset_id(db());  // verify fee is a legit asset 
   const auto& bbi = db().get_index_type<blinded_balance_index>();
   const auto& cidx = bbi.indices().get<by_commitment>();
   for( const auto& out : o.outputs )
   {
      for( const auto& a : out.owner.account_auths )
         a.first(d); // verify all accounts exist and are valid
   }
   for( const auto& in : o.inputs )
   {
      auto itr = cidx.find( in.commitment );
      GRAPHENE_ASSERT( itr != cidx.end(), blind_transfer_unknown_commitment, "", ("commitment",in.commitment) );
      FC_ASSERT( itr->asset_id == o.fee.asset_id );
      FC_ASSERT( itr->owner == in.owner );
   }
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result blind_transfer_evaluator::do_apply( const blind_transfer_operation& o ) 
{ try {
   db().adjust_balance( o.fee_payer(), o.fee ); // deposit the fee to the temp account
   const auto& bbi = db().get_index_type<blinded_balance_index>();
   const auto& cidx = bbi.indices().get<by_commitment>();
   for( const auto& in : o.inputs )
   {
      auto itr = cidx.find( in.commitment );
      GRAPHENE_ASSERT( itr != cidx.end(), blind_transfer_unknown_commitment, "", ("commitment",in.commitment) );
      db().remove( *itr );
   }
   for( const auto& out : o.outputs )
   {
      db().create<blinded_balance_object>( [&]( blinded_balance_object& obj ){
          obj.asset_id   = o.fee.asset_id;
          obj.owner      = out.owner;
          obj.commitment = out.commitment;
      });
   }
   const auto& add = o.fee.asset_id(db()).dynamic_asset_data_id(db());  
   db().modify( add, [&]( asset_dynamic_data_object& obj ){
      obj.confidential_supply -= o.fee.amount;
      FC_ASSERT( obj.confidential_supply >= 0 );
   });

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void blind_transfer_evaluator::pay_fee()
{
   if( db().head_block_time() >= HARDFORK_563_TIME )
      pay_fba_fee( fba_accumulator_id_blind_transfer );
   else
      generic_evaluator::pay_fee();
}

void_result unblind_to_pq_account_evaluator::do_evaluate( const unblind_to_pq_account_operation& o )
{ try {
   const auto& d = db();

   // BLOCKER-3: operation tag 78 exists only from PQ serialization activation
   // on. A pre-fork node rejects the unknown tag, so accepting it earlier would
   // split the network.
   FC_ASSERT( d.is_pq_serialization_active(),
              "unblind_to_pq_account is not enabled before the BTS-PQ-1 hardfork" );

   // Exit window available for pq_exit_window_seconds from the committee vote
   // that disabled confidential ops (BSIP-141). The vote time is recorded in
   // chain_parameters.pq_confidential_disabled_time; fall back to the hardfork
   // time only if no vote time is recorded (legacy path).
   const auto& chain_params = d.get_global_properties().parameters;
   auto exit_window_seconds = chain_params.get_pq_exit_window_seconds();
   auto disabled_time = chain_params.get_pq_confidential_disabled_time();
   fc::time_point_sec disabled_tp =
      disabled_time != 0 ? fc::time_point_sec(disabled_time) : HARDFORK_BTS_PQ_1_TIME;
   auto exit_window_end = disabled_tp + fc::seconds(exit_window_seconds);
   FC_ASSERT( d.head_block_time() < exit_window_end,
              "Exit window has closed; blinded balances are permanently locked after sunset" );

   o.fee.asset_id(d);  // verify fee is a legit asset
   FC_ASSERT( o.fee.asset_id == o.amount.asset_id,
              "The fee and the unblinded amount must use the same asset" );

   // R14-05: bound the amount before it is turned into a uint64 Pedersen value.
   // A negative share_type would wrap into a huge commitment value, and an
   // amount above the chain-wide supply cap cannot be backed by the
   // confidential pool.
   FC_ASSERT( o.amount.amount > 0,
              "The unblinded amount must be positive", ("amount", o.amount) );
   FC_ASSERT( o.amount.amount <= GRAPHENE_MAX_SHARE_SUPPLY,
              "The unblinded amount exceeds the maximum share supply", ("amount", o.amount) );

   const auto& bbi = d.get_index_type<blinded_balance_index>();
   const auto& cidx = bbi.indices().get<by_commitment>();
   std::vector<fc::ecc::commitment_type> input_commitments;
   input_commitments.reserve( o.inputs.size() );
   for( const auto& in : o.inputs )
   {
      auto itr = cidx.find( in.commitment );
      FC_ASSERT( itr != cidx.end(), "Unknown commitment in unblind operation", ("commitment",in.commitment) );
      FC_ASSERT( itr->owner == in.owner, "Blinded balance owner does not match the input owner" );
      // Asset binding: a blinded balance of asset X must not be unblinded as asset Y.
      FC_ASSERT( itr->asset_id == o.amount.asset_id,
                 "Blinded balance asset does not match the unblinded amount asset",
                 ("balance_asset", itr->asset_id)("amount_asset", o.amount.asset_id) );
      input_commitments.push_back( itr->commitment );
   }

   // Pedersen opening and sum equality: sum(inputs) must equal
   // blind(blinding_factor, amount) = blinding_factor*G + amount*H.
   // Individual openings cannot be checked because the operation carries one
   // blinding factor for the whole input set; the sum is the strongest
   // statement the wire format supports. It proves that the supplied blinding
   // factor opens the inputs to exactly o.amount, and rejects both a wrong
   // amount and a wrong blinding factor.
   const std::vector<fc::ecc::commitment_type> unblinded_sum{
      fc::ecc::blind( o.blinding_factor, static_cast<uint64_t>( o.amount.amount.value ) ) };
   FC_ASSERT( fc::ecc::verify_sum( input_commitments, unblinded_sum, 0 ),
              "Input commitments do not open to the unblinded amount with the supplied blinding factor" );

   // Frontier: per-input range proofs cannot be checked here. blind_input
   // carries only commitment and owner, and blinded_balance_object does not
   // persist the range proof supplied at creation, so there is no proof to
   // verify. The amount bounds above are the only range enforcement available
   // until a protocol change carries the proofs (recorded in the group evidence).

   // Verify destination account exists
   o.to(d);

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

void_result unblind_to_pq_account_evaluator::do_apply( const unblind_to_pq_account_operation& o )
{ try {
   database& d = db();

   const auto& bbi = d.get_index_type<blinded_balance_index>();
   const auto& cidx = bbi.indices().get<by_commitment>();
   for( const auto& in : o.inputs )
   {
      auto itr = cidx.find( in.commitment );
      FC_ASSERT( itr != cidx.end() );
      FC_ASSERT( itr->owner == in.owner );
      db().remove( *itr );
   }

   // Update destination account's memo key to PQ variant if provided
   if( o.pq_memo_key && o.pq_memo_key->which() != 0 )
   {
      // account_options.memo_key is public_key_type (legacy); PQ memo keys handled via registry
   }

   // R14-05: the unblinded amount leaves the confidential pool. Without this
   // debit the operation mints: the destination's public balance grows while
   // confidential_supply is never reduced. The fee is paid from the
   // destination's public balance, so only the amount is debited here.
   const auto& add = o.amount.asset_id( d ).dynamic_asset_data_id( d );
   d.modify( add, [&]( asset_dynamic_data_object& obj ){
      obj.confidential_supply -= o.amount.amount;
      FC_ASSERT( obj.confidential_supply >= 0, "Confidential supply underflow on unblind" );
   } );

   // Credit the unblinded amount to the destination account
   d.adjust_balance( o.to, o.amount );

   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

} } // graphene::chain
