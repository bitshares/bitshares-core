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
#include <graphene/chain/transfer_evaluator.hpp>
#include <graphene/chain/account_object.hpp>
#include <graphene/chain/exceptions.hpp>
#include <graphene/chain/hardfork.hpp>
#include <graphene/chain/is_authorized_asset.hpp>

namespace graphene { namespace chain {
void_result transfer_evaluator::do_evaluate( const transfer_operation& op )
{ try {
   
   const database& d = db();

   const account_object& from_account    = op.from(d);
   const account_object& to_account      = op.to(d);
   const asset_object&   asset_type      = op.amount.asset_id(d);

   try {

      GRAPHENE_ASSERT(
         is_authorized_asset( d, from_account, asset_type ),
         transfer_from_account_not_whitelisted,
         "'from' account ${from} is not whitelisted for asset ${asset}",
         ("from",op.from)
         ("asset",op.amount.asset_id)
         );
      GRAPHENE_ASSERT(
         is_authorized_asset( d, to_account, asset_type ),
         transfer_to_account_not_whitelisted,
         "'to' account ${to} is not whitelisted for asset ${asset}",
         ("to",op.to)
         ("asset",op.amount.asset_id)
         );

      if( asset_type.is_transfer_restricted() )
      {
         GRAPHENE_ASSERT(
            from_account.id == asset_type.issuer || to_account.id == asset_type.issuer,
            transfer_restricted_transfer_asset,
            "Asset ${asset} has transfer_restricted flag enabled",
            ("asset", op.amount.asset_id)
          );
      }

      // BTS-PQ-1: Advisory warning for legacy secp256k1 authority usage after hard fork
      if( d.head_block_time() >= HARDFORK_BTS_PQ_1_TIME )
      {
         const auto& from_auth = from_account.active;
         bool from_has_pq = false;
         for( const auto& ka : from_auth.pq_key_auths.value )
            if( ka.second > 0 ) { from_has_pq = true; break; }
         if( !from_has_pq )
            wlog( "ADVISORY: Transfer from account '${a}' uses legacy secp256k1-only active authority "
                  "after PQ hard fork; migrate to PQ keys before legacy sunset", ("a", from_account.name) );
         const auto& to_auth = to_account.active;
         bool to_has_pq = false;
         for( const auto& ka : to_auth.pq_key_auths.value )
            if( ka.second > 0 ) { to_has_pq = true; break; }
         if( !to_has_pq )
            wlog( "ADVISORY: Transfer to account '${a}' uses legacy secp256k1-only active authority "
                  "after PQ hard fork; migrate to PQ keys before legacy sunset", ("a", to_account.name) );
      }

      // BTS-PQ-1: Migration ladder (spec 4.11). At the committee-configured
      // pq_witness_deadline (activation + 6 months by default), a classical-only
      // authority can no longer be the recipient of a transfer. Senders see
      // the rejection before signing, when a human is present.
      uint32_t witness_deadline = d.get_global_properties().parameters.get_pq_witness_deadline();
      if( witness_deadline != 0 && d.head_block_time() >= fc::time_point_sec( witness_deadline ) )
      {
         const auto& to_auth = to_account.active;
         bool to_has_pq = false;
         for( const auto& ka : to_auth.pq_key_auths.value )
            if( ka.second > 0 ) { to_has_pq = true; break; }
         if( !to_has_pq )
            FC_THROW_EXCEPTION( fc::exception,
                                "Transfer to account '${a}' is rejected: its active authority is classical-only "
                                "and cannot receive transfers after the PQ witness deadline. "
                                "Add a PQ key to the account's active authority.",
                                ("a", to_account.name) );
      }

      // BTS-PQ-1: Protected Profile vault mode (BSIP-150, Fork 2).
      // When pq_protected_profile_active is set and the sender has vault_mode,
      // outgoing transfers require guardian quorum. Guardian signature
      // infrastructure is added separately; vault transfers are rejected
      // until then.
      if( d.get_global_properties().parameters.get_pq_protected_profile_active() )
      {
         if( from_account.options.pq_protected_profile.value.valid()
             && from_account.options.pq_protected_profile.value->vault_mode )
            FC_THROW_EXCEPTION( fc::exception,
                                "Account '${a}' is in vault mode; outgoing transfers require guardian quorum",
                                ("a", from_account.name) );
      }

      bool insufficient_balance = d.get_balance( from_account, asset_type ).amount >= op.amount.amount;
      FC_ASSERT( insufficient_balance,
                 "Insufficient Balance: ${balance}, unable to transfer '${total_transfer}' from account '${a}' to '${t}'", 
                 ("a",from_account.name)("t",to_account.name)("total_transfer",d.to_pretty_string(op.amount))("balance",d.to_pretty_string(d.get_balance(from_account, asset_type))) );

      return void_result();
   } FC_RETHROW_EXCEPTIONS( error, "Unable to transfer ${a} from ${f} to ${t}", ("a",d.to_pretty_string(op.amount))("f",op.from(d).name)("t",op.to(d).name) );

}  FC_CAPTURE_AND_RETHROW( (op) ) }

void_result transfer_evaluator::do_apply( const transfer_operation& o )
{ try {
   db().adjust_balance( o.from, -o.amount );
   db().adjust_balance( o.to, o.amount );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }



void_result override_transfer_evaluator::do_evaluate( const override_transfer_operation& op )
{ try {
   const database& d = db();

   const asset_object&   asset_type      = op.amount.asset_id(d);
   GRAPHENE_ASSERT(
      asset_type.can_override(),
      override_transfer_not_permitted,
      "override_transfer not permitted for asset ${asset}",
      ("asset", op.amount.asset_id)
      );
   FC_ASSERT( asset_type.issuer == op.issuer );

   const account_object& from_account    = op.from(d);
   const account_object& to_account      = op.to(d);

   FC_ASSERT( is_authorized_asset( d, to_account, asset_type ),
              "The to_account is not allowed to transact the asset" );
   // Since hard fork core-2295, do not check asset authorization limitations on from_account for override_transfer
   // TODO code cleanup: if applicable (could be false due to proposals),
   //      remove the check and the assertion below after the hard fork time, keep the comment about reasoning above
   if( !HARDFORK_CORE_2295_PASSED(d.head_block_time()) )
   {
      FC_ASSERT( is_authorized_asset( d, from_account, asset_type ),
                 "The from_account is not allowed to transact the asset" );
   }

   FC_ASSERT( d.get_balance( from_account, asset_type ).amount >= op.amount.amount,
              "", ("total_transfer",op.amount)("balance",d.get_balance(from_account, asset_type).amount) );

   return void_result();
} FC_CAPTURE_AND_RETHROW( (op) ) }

void_result override_transfer_evaluator::do_apply( const override_transfer_operation& o )
{ try {
   db().adjust_balance( o.from, -o.amount );
   db().adjust_balance( o.to, o.amount );
   return void_result();
} FC_CAPTURE_AND_RETHROW( (o) ) }

} } // graphene::chain
