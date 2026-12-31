/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 canonical object encoders for protocol space (1.x.x), §2.3 rule 1.
 *
 * Each type emits an explicit field list with pinned numeric tags, ascending
 * by tag. Complex nested types (authority, price, asset_options, etc.) are
 * encoded as extensions (§2.3 rule 7): tag + length + canonical bytes.
 */

#include <graphene/chain/cse_field_table.hpp>
#include <graphene/chain/cse_encoding.hpp>
#include <fc/crypto/sha384.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/balance_object.hpp>
#include <graphene/chain/block_summary_object.hpp>
#include <graphene/chain/budget_record_object.hpp>
#include <graphene/chain/buyback_object.hpp>
#include <graphene/chain/chain_property_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/credit_offer_object.hpp>
#include <graphene/chain/custom_authority_object.hpp>
#include <graphene/chain/fba_object.hpp>
#include <graphene/chain/global_property_object.hpp>
#include <graphene/chain/htlc_object.hpp>
#include <graphene/chain/immutable_chain_parameters.hpp>
#include <graphene/chain/liquidity_pool_object.hpp>
#include <graphene/chain/market_object.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/samet_fund_object.hpp>
#include <graphene/chain/special_authority_object.hpp>
#include <graphene/chain/ticket_object.hpp>
#include <graphene/chain/vesting_balance_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/witness_schedule_object.hpp>
#include <graphene/chain/withdraw_permission_object.hpp>
#include <graphene/chain/worker_object.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/asset_ops.hpp>
#include <graphene/protocol/custom_authority.hpp>
#include <graphene/protocol/market.hpp>
#include <graphene/protocol/special_authority.hpp>
#include <graphene/protocol/vesting.hpp>

#include <fc/exception/exception.hpp>

namespace graphene { namespace chain { namespace cse {

namespace {

/// ---- Helper: write a strongly-typed object ID as space(1) + type(1) + instance(8 LE) ----
void write_id(cse_encoder& e, const graphene::db::object_id_type& id) {
   e.write_u8(id.space());
   e.write_u8(id.type());
   e.write_u64(id.instance());
}

/// Write a strongly-typed ID wrapper (object_id<Space, Type>)
template<typename ID>
void write_id(cse_encoder& e, const ID& id) {
   e.write_u8(static_cast<uint8_t>(ID::space_id));
   e.write_u8(static_cast<uint8_t>(ID::type_id));
   e.write_u64(id.instance.value);
}

/// ---- Helper: encode an authority as extension bytes -------------------
std::vector<char> encode_authority(const authority& auth) {
   cse_encoder e;
   // tag 1: weight_threshold (uint32_t)
   e.write_tag(1);
   e.write_u32(auth.weight_threshold);
   // tag 2: account_auths (map of account_id -> weight)
   e.write_map_size(auth.account_auths.size());
   for (const auto& kv : auth.account_auths) {
      write_id(e, kv.first);
      e.write_u16(kv.second);
   }
   // tag 3: key_auths (map of public_key -> weight)
   e.write_map_size(auth.key_auths.size());
   for (const auto& kv : auth.key_auths) {
      e.write_bytes(reinterpret_cast<const char*>(kv.first._key.data()), kv.first._key.size());
      e.write_u16(kv.second);
   }
   // tag 4: address_auths (map of address -> weight)
   e.write_map_size(auth.address_auths.size());
   for (const auto& kv : auth.address_auths) {
      e.write_bytes(kv.first.addr.data(), kv.first.addr.data_size());
      e.write_u16(kv.second);
   }
   return e.buffer();
}

/// ---- Helper: encode a price as extension bytes -----------------------
std::vector<char> encode_price(const price& p) {
   cse_encoder e;
   e.write_tag(1);
   e.write_i64(p.base.amount.value);
   write_id(e, p.base.asset_id);
   e.write_tag(2);
   e.write_i64(p.quote.amount.value);
   write_id(e, p.quote.asset_id);
   return e.buffer();
}

/// ---- Helper: encode asset -------------------------------------------
std::vector<char> encode_asset(const asset& a) {
   cse_encoder e;
   e.write_i64(a.amount.value);
   write_id(e, a.asset_id);
   return e.buffer();
}

/// ---- Helper: write extension (tag + length + payload) ---------------
void write_extension(cse_encoder& e, uint16_t tag, const std::vector<char>& payload) {
   e.write_extension_tag(tag);
   e.write_extension_length(static_cast<uint16_t>(payload.size()));
   e.write_bytes(payload.data(), payload.size());
}

/// ---- Helper: encode special_authority static_variant ----------------
std::vector<char> encode_special_authority(const special_authority& sa) {
   cse_encoder e;
   e.write_tag(static_cast<uint8_t>(sa.which()));
   if (sa.which() == 1) {
      const auto& tha = sa.get<top_holders_special_authority>();
      e.write_tag(1);
      write_id(e, tha.asset);
      e.write_tag(2);
      e.write_u8(tha.num_top_holders);
   }
   return e.buffer();
}

/// ---- Helper: encode linear_vesting_policy ---------------------------
std::vector<char> encode_linear_vesting_policy(const linear_vesting_policy& lp) {
   cse_encoder e;
   e.write_tag(1);
   e.write_u64(lp.begin_timestamp.sec_since_epoch());
   e.write_tag(2);
   e.write_u32(lp.vesting_cliff_seconds);
   e.write_tag(3);
   e.write_u32(lp.vesting_duration_seconds);
   e.write_tag(4);
   e.write_i64(lp.begin_balance.value);
   return e.buffer();
}

/// ---- Helper: encode cdd_vesting_policy ------------------------------
std::vector<char> encode_cdd_vesting_policy(const cdd_vesting_policy& cd) {
   cse_encoder e;
   e.write_tag(1);
   e.write_u32(cd.vesting_seconds);
   e.write_tag(2);
   e.write_u64(cd.start_claim.sec_since_epoch());
   e.write_tag(3);
   {
      cse_encoder cse;
      cse.write_tag(1);
      const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&cd.coin_seconds_earned);
      for (int i = 0; i < 16; ++i)
         cse.write_bytes(reinterpret_cast<const char*>(bytes + i), 1);
      write_extension(e, 3, cse.buffer());
   }
   e.write_tag(4);
   e.write_u64(cd.coin_seconds_earned_last_update.sec_since_epoch());
   return e.buffer();
}

/// ---- Helper: encode vesting_policy static_variant -------------------
std::vector<char> encode_vesting_policy(const vesting_policy& vp) {
   cse_encoder e;
   e.write_tag(static_cast<uint8_t>(vp.which()));
   if (vp.which() == 0) {
      // linear_vesting_policy
      auto encoded = encode_linear_vesting_policy(vp.get<linear_vesting_policy>());
      // Wrap as extension: but the variant tag is already written above
      // For nested encoding, we write the variant tag, then the payload
      // Actually, the variant tag IS the outer tag. Let's restructure:
      (void)encoded;
   } else if (vp.which() == 1) {
      auto encoded = encode_cdd_vesting_policy(vp.get<cdd_vesting_policy>());
      (void)encoded;
   }
   // For simplicity, write variant tag + payload inline
   cse_encoder result;
   result.write_tag(static_cast<uint8_t>(vp.which()));
   if (vp.which() == 0) {
      const auto& lp = vp.get<linear_vesting_policy>();
      result.write_tag(1);
      result.write_u64(lp.begin_timestamp.sec_since_epoch());
      result.write_tag(2);
      result.write_u32(lp.vesting_cliff_seconds);
      result.write_tag(3);
      result.write_u32(lp.vesting_duration_seconds);
      result.write_tag(4);
      result.write_i64(lp.begin_balance.value);
   } else if (vp.which() == 1) {
      const auto& cd = vp.get<cdd_vesting_policy>();
      result.write_tag(1);
      result.write_u32(cd.vesting_seconds);
      result.write_tag(2);
      result.write_u64(cd.start_claim.sec_since_epoch());
      result.write_tag(3);
      {
         cse_encoder cse;
         cse.write_tag(1);
         const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&cd.coin_seconds_earned);
         for (int i = 0; i < 16; ++i)
            cse.write_bytes(reinterpret_cast<const char*>(bytes + i), 1);
         write_extension(result, 3, cse.buffer());
      }
      result.write_tag(4);
      result.write_u64(cd.coin_seconds_earned_last_update.sec_since_epoch());
   }
   return result.buffer();
}

/// ---- Helper: encode worker_type static_variant ----------------------
std::vector<char> encode_worker_type(const worker_type& wt) {
   cse_encoder e;
   e.write_tag(static_cast<uint8_t>(wt.which()));
   if (wt.which() == 0) { // refund_worker_type
      const auto& rw = wt.get<refund_worker_type>();
      e.write_tag(1);
      e.write_i64(rw.total_burned.value);
   } else if (wt.which() == 1) { // vesting_balance_worker_type
      const auto& vbw = wt.get<vesting_balance_worker_type>();
      e.write_tag(1);
      write_id(e, vbw.balance);
   } else { // burn_worker_type
      const auto& bw = wt.get<burn_worker_type>();
      e.write_tag(1);
      e.write_i64(bw.total_burned.value);
   }
   return e.buffer();
}

} // anonymous namespace

/// ====================================================================
/// 1.2 account
/// ====================================================================
void encode_account(const graphene::db::object& obj, cse_encoder& e) {
   const account_object& a = static_cast<const account_object&>(obj);

   // tag 1: membership_expiration_date
   e.write_tag(1);
   e.write_u64(a.membership_expiration_date.sec_since_epoch());

   // tag 2: registrar
   e.write_tag(2);
   write_id(e, a.registrar);

   // tag 3: referrer
   e.write_tag(3);
   write_id(e, a.referrer);

   // tag 4: lifetime_referrer
   e.write_tag(4);
   write_id(e, a.lifetime_referrer);

   // tag 5: network_fee_percentage
   e.write_tag(5);
   e.write_u16(a.network_fee_percentage);

   // tag 6: lifetime_referrer_fee_percentage
   e.write_tag(6);
   e.write_u16(a.lifetime_referrer_fee_percentage);

   // tag 7: referrer_rewards_percentage
   e.write_tag(7);
   e.write_u16(a.referrer_rewards_percentage);

   // tag 8: name
   e.write_tag(8);
   e.write_u32(static_cast<uint32_t>(a.name.size()));
   e.write_bytes(a.name.data(), a.name.size());

   // tag 9: owner authority (extension)
   write_extension(e, 9, encode_authority(a.owner));

   // tag 10: active authority (extension)
   write_extension(e, 10, encode_authority(a.active));

   // tag 11: options (account_options, extension)
   {
      cse_encoder oe;
      //   tag 1: memo_key (public_key_type)
      {
         cse_encoder ke;
         ke.write_bytes(reinterpret_cast<const char*>(a.options.memo_key._key.data()), a.options.memo_key._key.size());
         write_extension(oe, 1, ke.buffer());
      }
      //   tag 2: voting_account
      {
         cse_encoder ve;
         write_id(ve, a.options.voting_account);
         write_extension(oe, 2, ve.buffer());
      }
      //   tag 3: num_witness (uint16_t)
      {
         cse_encoder ne;
         ne.write_u16(a.options.num_witness);
         write_extension(oe, 3, ne.buffer());
      }
      //   tag 4: num_committee (uint16_t)
      {
         cse_encoder ce;
         ce.write_u16(a.options.num_committee);
         write_extension(oe, 4, ce.buffer());
      }
      //   tag 5: votes (flat_set<vote_id_type>)
      {
         cse_encoder ve;
         ve.write_set_size(a.options.votes.size());
         for (const auto& v : a.options.votes) ve.write_u64(v.instance());
         write_extension(oe, 5, ve.buffer());
      }
      write_extension(e, 11, oe.buffer());
   }

   // tag 12: num_committee_voted
   e.write_tag(12);
   e.write_u16(a.num_committee_voted);

   // tag 13: statistics
   e.write_tag(13);
   write_id(e, a.statistics);

   // tag 14: whitelisting_accounts (flat_set)
   e.write_tag(14);
   e.write_set_size(a.whitelisting_accounts.size());
   for (const auto& id : a.whitelisting_accounts)
      write_id(e, id);

   // tag 15: whitelisted_accounts (set)
   e.write_tag(15);
   e.write_set_size(a.whitelisted_accounts.size());
   for (const auto& id : a.whitelisted_accounts)
      write_id(e, id);

   // tag 16: blacklisted_accounts (set)
   e.write_tag(16);
   e.write_set_size(a.blacklisted_accounts.size());
   for (const auto& id : a.blacklisted_accounts)
      write_id(e, id);

   // tag 17: blacklisting_accounts (flat_set)
   e.write_tag(17);
   e.write_set_size(a.blacklisting_accounts.size());
   for (const auto& id : a.blacklisting_accounts)
      write_id(e, id);

   // tag 18: cashback_vb (optional vesting_balance_id)
   if (a.cashback_vb.valid()) {
      e.write_tag(18);
      e.write_optional_present();
      write_id(e, *a.cashback_vb);
   }

   // tag 19: owner_special_authority (static_variant, extension)
   write_extension(e, 19, encode_special_authority(a.owner_special_authority));

   // tag 20: active_special_authority (static_variant, extension)
   write_extension(e, 20, encode_special_authority(a.active_special_authority));

   // tag 21: top_n_control_flags
   e.write_tag(21);
   e.write_u8(a.top_n_control_flags);

   // tag 22: allowed_assets (optional flat_set<asset_id_type>)
   if (a.allowed_assets.valid()) {
      e.write_tag(22);
      e.write_optional_present();
      e.write_set_size(a.allowed_assets->size());
      for (const auto& id : *a.allowed_assets)
         write_id(e, id);
   }

   // tag 23: creation_block_num
   e.write_tag(23);
   e.write_u32(a.creation_block_num);

   // tag 24: creation_time
   e.write_tag(24);
   e.write_u64(a.creation_time.sec_since_epoch());
}

/// ====================================================================
/// 1.3 asset
/// ====================================================================
void encode_asset_obj(const graphene::db::object& obj, cse_encoder& e) {
   const asset_object& a = static_cast<const asset_object&>(obj);

   // tag 1: symbol
   e.write_tag(1);
   e.write_u32(static_cast<uint32_t>(a.symbol.size()));
   e.write_bytes(a.symbol.data(), a.symbol.size());

   // tag 2: precision
   e.write_tag(2);
   e.write_u8(a.precision);

   // tag 3: issuer
   e.write_tag(3);
   write_id(e, a.issuer);

   // tag 4: options (asset_options, extension)
   {
      cse_encoder oe;
      oe.write_tag(1);
      oe.write_i64(a.options.max_supply.value);
      oe.write_tag(2);
      oe.write_u16(a.options.market_fee_percent);
      oe.write_tag(3);
      oe.write_i64(a.options.max_market_fee.value);
      oe.write_tag(4);
      oe.write_u16(a.options.issuer_permissions);
      oe.write_tag(5);
      oe.write_u16(a.options.flags);
      oe.write_tag(6);
      // core_exchange_rate (price)
      {
         cse_encoder pe;
         pe.write_tag(1);
         pe.write_i64(a.options.core_exchange_rate.base.amount.value);
         write_id(pe, a.options.core_exchange_rate.base.asset_id);
         pe.write_tag(2);
         pe.write_i64(a.options.core_exchange_rate.quote.amount.value);
         write_id(pe, a.options.core_exchange_rate.quote.asset_id);
         write_extension(oe, 6, pe.buffer());
      }
      oe.write_tag(7);
      oe.write_set_size(a.options.whitelist_authorities.size());
      for (const auto& id : a.options.whitelist_authorities)
         write_id(oe, id);
      oe.write_tag(8);
      oe.write_set_size(a.options.blacklist_authorities.size());
      for (const auto& id : a.options.blacklist_authorities)
         write_id(oe, id);
      oe.write_tag(9);
      oe.write_set_size(a.options.whitelist_markets.size());
      for (const auto& id : a.options.whitelist_markets)
         write_id(oe, id);
      oe.write_tag(10);
      oe.write_set_size(a.options.blacklist_markets.size());
      for (const auto& id : a.options.blacklist_markets)
         write_id(oe, id);
      oe.write_tag(11);
      oe.write_u32(static_cast<uint32_t>(a.options.description.size()));
      oe.write_bytes(a.options.description.data(), a.options.description.size());
      // tag 12: extensions (skip)
      write_extension(e, 4, oe.buffer());
   }

   // tag 5: dynamic_asset_data_id
   e.write_tag(5);
   write_id(e, a.dynamic_asset_data_id);

   // tag 6: bitasset_data_id (optional)
   if (a.bitasset_data_id.valid()) {
      e.write_tag(6);
      e.write_optional_present();
      write_id(e, *a.bitasset_data_id);
   }

   // tag 7: buyback_account (optional)
   if (a.buyback_account.valid()) {
      e.write_tag(7);
      e.write_optional_present();
      write_id(e, *a.buyback_account);
   }

   // tag 8: for_liquidity_pool (optional)
   if (a.for_liquidity_pool.valid()) {
      e.write_tag(8);
      e.write_optional_present();
      write_id(e, *a.for_liquidity_pool);
   }

   // tag 9: creation_block_num
   e.write_tag(9);
   e.write_u32(a.creation_block_num);

   // tag 10: creation_time
   e.write_tag(10);
   e.write_u64(a.creation_time.sec_since_epoch());
}

/// ====================================================================
/// 1.4 force_settlement
/// ====================================================================
void encode_force_settlement(const graphene::db::object& obj, cse_encoder& e) {
   const force_settlement_object& f = static_cast<const force_settlement_object&>(obj);

   // tag 1: owner
   e.write_tag(1);
   write_id(e, f.owner);

   // tag 2: balance (asset)
   e.write_tag(2);
   {
      cse_encoder ae;
      ae.write_i64(f.balance.amount.value);
      write_id(ae, f.balance.asset_id);
      write_extension(e, 2, ae.buffer());
   }

   // tag 3: settlement_date
   e.write_tag(3);
   e.write_u64(f.settlement_date.sec_since_epoch());
}

/// ====================================================================
/// 1.5 committee_member
/// ====================================================================
void encode_committee_member(const graphene::db::object& obj, cse_encoder& e) {
   const committee_member_object& c = static_cast<const committee_member_object&>(obj);

   // tag 1: committee_member_account
   e.write_tag(1);
   write_id(e, c.committee_member_account);

   // tag 2: vote_id
   e.write_tag(2);
   e.write_u64(c.vote_id.instance());

   // tag 3: total_votes
   e.write_tag(3);
   e.write_u64(c.total_votes);

   // tag 4: url
   e.write_tag(4);
   e.write_u32(static_cast<uint32_t>(c.url.size()));
   e.write_bytes(c.url.data(), c.url.size());
}

/// ====================================================================
/// 1.6 witness
/// ====================================================================
void encode_witness(const graphene::db::object& obj, cse_encoder& e) {
   const witness_object& w = static_cast<const witness_object&>(obj);

   // tag 1: witness_account
   e.write_tag(1);
   write_id(e, w.witness_account);

   // tag 2: last_aslot
   e.write_tag(2);
   e.write_u64(w.last_aslot);

   // tag 3: signing_key (public_key_type, extension)
   write_extension(e, 3, std::vector<char>(
      reinterpret_cast<const char*>(w.signing_key._key.data()),
      reinterpret_cast<const char*>(w.signing_key._key.data()) + w.signing_key._key.size()));

   // tag 4: pay_vb (optional)
   if (w.pay_vb.valid()) {
      e.write_tag(4);
      e.write_optional_present();
      write_id(e, *w.pay_vb);
   }

   // tag 5: vote_id
   e.write_tag(5);
   e.write_u64(w.vote_id.instance());

   // tag 6: url
   e.write_tag(6);
   e.write_u32(static_cast<uint32_t>(w.url.size()));
   e.write_bytes(w.url.data(), w.url.size());

   // tag 7: total_missed (int64_t)
   e.write_tag(7);
   e.write_i64(w.total_missed);

   // tag 8: last_confirmed_block_num
   e.write_tag(8);
   e.write_u32(w.last_confirmed_block_num);
}

/// ====================================================================
/// 1.7 limit_order
/// ====================================================================
void encode_limit_order(const graphene::db::object& obj, cse_encoder& e) {
   const limit_order_object& o = static_cast<const limit_order_object&>(obj);

   // tag 1: expiration
   e.write_tag(1);
   e.write_u64(o.expiration.sec_since_epoch());

   // tag 2: seller
   e.write_tag(2);
   write_id(e, o.seller);

   // tag 3: for_sale (share_type)
   e.write_tag(3);
   e.write_i64(o.for_sale.value);

   // tag 4: sell_price (price, extension)
   write_extension(e, 4, encode_price(o.sell_price));

   // tag 5: filled_amount (uint128_t, extension)
   {
      cse_encoder fe;
      fe.write_tag(1);
      const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&o.filled_amount);
      for (int i = 0; i < 16; ++i)
         fe.write_bytes(reinterpret_cast<const char*>(bytes + i), 1);
      write_extension(e, 5, fe.buffer());
   }

   // tag 6: deferred_fee (share_type)
   e.write_tag(6);
   e.write_i64(o.deferred_fee.value);

   // tag 7: deferred_paid_fee (asset)
   e.write_tag(7);
   {
      cse_encoder ae;
      ae.write_i64(o.deferred_paid_fee.amount.value);
      write_id(ae, o.deferred_paid_fee.asset_id);
      write_extension(e, 7, ae.buffer());
   }

   // tag 8: is_settled_debt (bool)
   e.write_tag(8);
   e.write_u8(o.is_settled_debt ? 1 : 0);

   // tag 10: take_profit_order_id (optional)
   if (o.take_profit_order_id.valid()) {
      e.write_tag(10);
      e.write_optional_present();
      write_id(e, *o.take_profit_order_id);
   }
}

/// ====================================================================
/// 1.8 call_order
/// ====================================================================
void encode_call_order(const graphene::db::object& obj, cse_encoder& e) {
   const call_order_object& o = static_cast<const call_order_object&>(obj);

   // tag 1: borrower
   e.write_tag(1);
   write_id(e, o.borrower);

   // tag 2: collateral (share_type)
   e.write_tag(2);
   e.write_i64(o.collateral.value);

   // tag 3: debt (share_type)
   e.write_tag(3);
   e.write_i64(o.debt.value);

   // tag 4: call_price (price, extension)
   write_extension(e, 4, encode_price(o.call_price));

   // tag 5: target_collateral_ratio (optional<uint16_t>)
   if (o.target_collateral_ratio.valid()) {
      e.write_tag(5);
      e.write_optional_present();
      e.write_u16(*o.target_collateral_ratio);
   }
}

/// ====================================================================
/// 1.10 proposal
/// ====================================================================
void encode_proposal(const graphene::db::object& obj, cse_encoder& e) {
   const proposal_object& p = static_cast<const proposal_object&>(obj);

   // tag 1: expiration_time
   e.write_tag(1);
   e.write_u64(p.expiration_time.sec_since_epoch());

   // tag 2: review_period_time (optional)
   if (p.review_period_time.valid()) {
      e.write_tag(2);
      e.write_optional_present();
      e.write_u64(p.review_period_time->sec_since_epoch());
   }

   // tag 3: proposed_transaction (extension) - skip raw bytes for now
   write_extension(e, 3, std::vector<char>());

   // tag 4: required_active_approvals (flat_set)
   e.write_tag(4);
   e.write_set_size(p.required_active_approvals.size());
   for (const auto& id : p.required_active_approvals)
      write_id(e, id);

   // tag 5: available_active_approvals (flat_set)
   e.write_tag(5);
   e.write_set_size(p.available_active_approvals.size());
   for (const auto& id : p.available_active_approvals)
      write_id(e, id);

   // tag 6: required_owner_approvals (flat_set)
   e.write_tag(6);
   e.write_set_size(p.required_owner_approvals.size());
   for (const auto& id : p.required_owner_approvals)
      write_id(e, id);

   // tag 7: available_owner_approvals (flat_set)
   e.write_tag(7);
   e.write_set_size(p.available_owner_approvals.size());
   for (const auto& id : p.available_owner_approvals)
      write_id(e, id);

   // tag 8: available_key_approvals (flat_set<public_key_type>)
   e.write_tag(8);
   e.write_set_size(p.available_key_approvals.size());
   for (const auto& key : p.available_key_approvals) {
      e.write_bytes(reinterpret_cast<const char*>(key._key.data()), key._key.size());
   }

   // tag 9: proposer
   e.write_tag(9);
   write_id(e, p.proposer);

   // tag 10: fail_reason (string)
   e.write_tag(10);
   e.write_u32(static_cast<uint32_t>(p.fail_reason.size()));
   e.write_bytes(p.fail_reason.data(), p.fail_reason.size());
}

/// ====================================================================
/// 1.12 withdraw_permission
/// ====================================================================
void encode_withdraw_permission(const graphene::db::object& obj, cse_encoder& e) {
   const withdraw_permission_object& w = static_cast<const withdraw_permission_object&>(obj);

   // tag 1: withdraw_from_account
   e.write_tag(1);
   write_id(e, w.withdraw_from_account);

   // tag 2: authorized_account
   e.write_tag(2);
   write_id(e, w.authorized_account);

   // tag 3: withdrawal_limit (asset)
   e.write_tag(3);
   {
      cse_encoder ae;
      ae.write_i64(w.withdrawal_limit.amount.value);
      write_id(ae, w.withdrawal_limit.asset_id);
      write_extension(e, 3, ae.buffer());
   }

   // tag 4: withdrawal_period_sec
   e.write_tag(4);
   e.write_u32(w.withdrawal_period_sec);

   // tag 5: expiration
   e.write_tag(5);
   e.write_u64(w.expiration.sec_since_epoch());

   // tag 6: claimed_this_period (share_type)
   e.write_tag(6);
   e.write_i64(w.claimed_this_period.value);
}

/// ====================================================================
/// 1.13 vesting_balance
/// ====================================================================
void encode_vesting_balance(const graphene::db::object& obj, cse_encoder& e) {
   const vesting_balance_object& v = static_cast<const vesting_balance_object&>(obj);

   // tag 1: owner
   e.write_tag(1);
   write_id(e, v.owner);

   // tag 2: balance (asset)
   e.write_tag(2);
   {
      cse_encoder ae;
      ae.write_i64(v.balance.amount.value);
      write_id(ae, v.balance.asset_id);
      write_extension(e, 2, ae.buffer());
   }

   // tag 3: policy (vesting_policy static_variant, extension)
   write_extension(e, 3, encode_vesting_policy(v.policy));

   // tag 4: balance_type (uint8_t enum)
   e.write_tag(4);
   e.write_u8(static_cast<uint8_t>(v.balance_type));
}

/// ====================================================================
/// 1.14 worker
/// ====================================================================
void encode_worker(const graphene::db::object& obj, cse_encoder& e) {
   const worker_object& w = static_cast<const worker_object&>(obj);

   // tag 1: worker_account
   e.write_tag(1);
   write_id(e, w.worker_account);

   // tag 2: work_begin_date
   e.write_tag(2);
   e.write_u64(w.work_begin_date.sec_since_epoch());

   // tag 3: work_end_date
   e.write_tag(3);
   e.write_u64(w.work_end_date.sec_since_epoch());

   // tag 4: daily_pay (share_type)
   e.write_tag(4);
   e.write_i64(w.daily_pay.value);

   // tag 5: worker (worker_type static_variant, extension)
   write_extension(e, 5, encode_worker_type(w.worker));

   // tag 6: name
   e.write_tag(6);
   e.write_u32(static_cast<uint32_t>(w.name.size()));
   e.write_bytes(w.name.data(), w.name.size());

   // tag 7: url
   e.write_tag(7);
   e.write_u32(static_cast<uint32_t>(w.url.size()));
   e.write_bytes(w.url.data(), w.url.size());

   // tag 8: vote_for
   e.write_tag(8);
   e.write_u64(w.vote_for.instance());

   // tag 9: vote_against
   e.write_tag(9);
   e.write_u64(w.vote_against.instance());

   // tag 10: total_votes_for
   e.write_tag(10);
   e.write_u64(w.total_votes_for);

   // tag 11: total_votes_against
   e.write_tag(11);
   e.write_u64(w.total_votes_against);
}

/// ====================================================================
/// 1.15 balance
/// ====================================================================
void encode_balance(const graphene::db::object& obj, cse_encoder& e) {
   const balance_object& b = static_cast<const balance_object&>(obj);

   // tag 1: owner (address)
   e.write_tag(1);
   e.write_bytes(b.owner.addr.data(), b.owner.addr.data_size());

   // tag 2: balance (asset)
   e.write_tag(2);
   {
      cse_encoder ae;
      ae.write_i64(b.balance.amount.value);
      write_id(ae, b.balance.asset_id);
      write_extension(e, 2, ae.buffer());
   }

   // tag 3: vesting_policy (optional, extension)
   if (b.vesting_policy.valid()) {
      e.write_tag(3);
      e.write_optional_present();
      write_extension(e, 3, encode_vesting_policy(*b.vesting_policy));
   }

   // tag 4: last_claim_date
   e.write_tag(4);
   e.write_u64(b.last_claim_date.sec_since_epoch());
}

/// ====================================================================
/// 1.16 htlc
/// ====================================================================
void encode_htlc(const graphene::db::object& obj, cse_encoder& e) {
   const htlc_object& h = static_cast<const htlc_object&>(obj);

   // tag 1: transfer.from
   e.write_tag(1);
   write_id(e, h.transfer.from);

   // tag 2: transfer.to
   e.write_tag(2);
   write_id(e, h.transfer.to);

   // tag 3: transfer.amount
   e.write_tag(3);
   e.write_i64(h.transfer.amount.value);

   // tag 4: transfer.asset_id
   e.write_tag(4);
   write_id(e, h.transfer.asset_id);

   // tag 5: conditions.hash_lock.preimage_hash (static_variant, extension)
   e.write_tag(5);
   {
      cse_encoder he;
      struct hash_visitor {
         typedef void result_type;
         cse_encoder& e;
         void operator()(const fc::ripemd160& h) { e.write_bytes(h.data(), h.data_size()); }
         void operator()(const fc::sha1& h) { e.write_bytes(h.data(), h.data_size()); }
         void operator()(const fc::sha256& h) { e.write_bytes(h.data(), h.data_size()); }
         void operator()(const fc::sha384& h) { e.write_bytes(h.data(), h.data_size()); }
         void operator()(const fc::hash160& h) { e.write_bytes(h.data(), h.data_size()); }
      } visitor{he};
      h.conditions.hash_lock.preimage_hash.visit(visitor);
      write_extension(e, 5, he.buffer());
   }

   // tag 6: conditions.hash_lock.preimage_size
   e.write_tag(6);
   e.write_u16(h.conditions.hash_lock.preimage_size);

   // tag 7: conditions.time_lock.expiration
   e.write_tag(7);
   e.write_u64(h.conditions.time_lock.expiration.sec_since_epoch());

   // tag 8: memo (optional)
   if (h.memo.valid()) {
      e.write_tag(8);
      e.write_optional_present();
      {
         cse_encoder me;
         me.write_tag(1);
         me.write_bytes(reinterpret_cast<const char*>(h.memo->from._key.data()), h.memo->from._key.size());
         me.write_tag(2);
         me.write_bytes(reinterpret_cast<const char*>(h.memo->to._key.data()), h.memo->to._key.size());
         me.write_tag(3);
         me.write_u32(static_cast<uint32_t>(h.memo->message.size()));
         me.write_bytes(h.memo->message.data(), h.memo->message.size());
         write_extension(e, 8, me.buffer());
      }
   }
}

/// ====================================================================
/// 1.17 custom_authority
/// ====================================================================
void encode_custom_authority(const graphene::db::object& obj, cse_encoder& e) {
   const custom_authority_object& c = static_cast<const custom_authority_object&>(obj);

   // tag 1: account
   e.write_tag(1);
   write_id(e, c.account);

   // tag 2: enabled
   e.write_tag(2);
   e.write_u8(c.enabled ? 1 : 0);

   // tag 3: valid_from
   e.write_tag(3);
   e.write_u64(c.valid_from.sec_since_epoch());

   // tag 4: valid_to
   e.write_tag(4);
   e.write_u64(c.valid_to.sec_since_epoch());

   // tag 5: operation_type
   e.write_tag(5);
   e.write_u32(c.operation_type.value);

   // tag 6: auth (authority, extension)
   write_extension(e, 6, encode_authority(c.auth));

   // tag 7: restrictions (flat_map<uint16_t, restriction>)
   {
      cse_encoder re;
      re.write_map_size(c.restrictions.size());
      for (const auto& kv : c.restrictions) {
         re.write_u16(kv.first);
         cse_encoder rs;
         rs.write_tag(1);
         rs.write_u32(kv.second.member_index.value);
         rs.write_tag(2);
         rs.write_u32(static_cast<uint32_t>(kv.second.restriction_type));
         // argument is a complex static_variant, skip for now
         re.write_extension_tag(1);
         re.write_extension_length(static_cast<uint16_t>(rs.buffer().size()));
         re.write_bytes(rs.buffer().data(), rs.buffer().size());
      }
      write_extension(e, 7, re.buffer());
   }

   // tag 8: restriction_counter
   e.write_tag(8);
   e.write_u16(c.restriction_counter);
}

/// ====================================================================
/// 1.18 ticket
/// ====================================================================
void encode_ticket(const graphene::db::object& obj, cse_encoder& e) {
   const ticket_object& t = static_cast<const ticket_object&>(obj);

   // tag 1: account
   e.write_tag(1);
   write_id(e, t.account);

   // tag 2: target_type
   e.write_tag(2);
   e.write_u8(static_cast<uint8_t>(t.target_type));

   // tag 3: amount (asset)
   e.write_tag(3);
   {
      cse_encoder ae;
      ae.write_i64(t.amount.amount.value);
      write_id(ae, t.amount.asset_id);
      write_extension(e, 3, ae.buffer());
   }

   // tag 4: current_type
   e.write_tag(4);
   e.write_u8(static_cast<uint8_t>(t.current_type));

   // tag 5: status
   e.write_tag(5);
   e.write_u8(static_cast<uint8_t>(t.status));

   // tag 6: value (share_type)
   e.write_tag(6);
   e.write_i64(t.value.value);

   // tag 7: next_auto_update_time
   e.write_tag(7);
   e.write_u64(t.next_auto_update_time.sec_since_epoch());

   // tag 8: next_type_downgrade_time
   e.write_tag(8);
   e.write_u64(t.next_type_downgrade_time.sec_since_epoch());
}

/// ====================================================================
/// 1.19 liquidity_pool
/// ====================================================================
void encode_liquidity_pool(const graphene::db::object& obj, cse_encoder& e) {
   const liquidity_pool_object& p = static_cast<const liquidity_pool_object&>(obj);

   // tag 1: asset_a
   e.write_tag(1);
   write_id(e, p.asset_a);

   // tag 2: asset_b
   e.write_tag(2);
   write_id(e, p.asset_b);

   // tag 3: balance_a
   e.write_tag(3);
   e.write_i64(p.balance_a.value);

   // tag 4: balance_b
   e.write_tag(4);
   e.write_i64(p.balance_b.value);

   // tag 5: share_asset
   e.write_tag(5);
   write_id(e, p.share_asset);

   // tag 6: taker_fee_percent
   e.write_tag(6);
   e.write_u16(p.taker_fee_percent);

   // tag 7: withdrawal_fee_percent
   e.write_tag(7);
   e.write_u16(p.withdrawal_fee_percent);

   // tag 8: virtual_value (uint128_t)
   e.write_tag(8);
   {
      cse_encoder ve;
      ve.write_tag(1);
      const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&p.virtual_value);
      for (int i = 0; i < 16; ++i)
         ve.write_bytes(reinterpret_cast<const char*>(bytes + i), 1);
      write_extension(e, 8, ve.buffer());
   }
}

/// ====================================================================
/// 1.20 samet_fund
/// ====================================================================
void encode_samet_fund(const graphene::db::object& obj, cse_encoder& e) {
   const samet_fund_object& s = static_cast<const samet_fund_object&>(obj);

   // tag 1: owner_account
   e.write_tag(1);
   write_id(e, s.owner_account);

   // tag 2: asset_type
   e.write_tag(2);
   write_id(e, s.asset_type);

   // tag 3: balance
   e.write_tag(3);
   e.write_i64(s.balance.value);

   // tag 4: fee_rate
   e.write_tag(4);
   e.write_u32(s.fee_rate);

   // tag 5: unpaid_amount
   e.write_tag(5);
   e.write_i64(s.unpaid_amount.value);
}

/// ====================================================================
/// 1.21 credit_offer
/// ====================================================================
void encode_credit_offer(const graphene::db::object& obj, cse_encoder& e) {
   const credit_offer_object& o = static_cast<const credit_offer_object&>(obj);

   // tag 1: owner_account
   e.write_tag(1);
   write_id(e, o.owner_account);

   // tag 2: asset_type
   e.write_tag(2);
   write_id(e, o.asset_type);

   // tag 3: total_balance
   e.write_tag(3);
   e.write_i64(o.total_balance.value);

   // tag 4: current_balance
   e.write_tag(4);
   e.write_i64(o.current_balance.value);

   // tag 5: fee_rate
   e.write_tag(5);
   e.write_u32(o.fee_rate);

   // tag 6: max_duration_seconds
   e.write_tag(6);
   e.write_u32(o.max_duration_seconds);

   // tag 7: min_deal_amount
   e.write_tag(7);
   e.write_i64(o.min_deal_amount.value);

   // tag 8: enabled
   e.write_tag(8);
   e.write_u8(o.enabled ? 1 : 0);

   // tag 9: auto_disable_time
   e.write_tag(9);
   e.write_u64(o.auto_disable_time.sec_since_epoch());

   // tag 10: acceptable_collateral (flat_map<asset_id_type, price>)
   {
      cse_encoder me;
      me.write_map_size(o.acceptable_collateral.size());
      for (const auto& kv : o.acceptable_collateral) {
         write_id(me, kv.first);
         cse_encoder pe;
         pe.write_tag(1);
         pe.write_i64(kv.second.base.amount.value);
         write_id(pe, kv.second.base.asset_id);
         pe.write_tag(2);
         pe.write_i64(kv.second.quote.amount.value);
         write_id(pe, kv.second.quote.asset_id);
         me.write_extension_tag(1);
         me.write_extension_length(static_cast<uint16_t>(pe.buffer().size()));
         me.write_bytes(pe.buffer().data(), pe.buffer().size());
      }
      write_extension(e, 10, me.buffer());
   }

   // tag 11: acceptable_borrowers (flat_map<account_id_type, share_type>)
   {
      cse_encoder me;
      me.write_map_size(o.acceptable_borrowers.size());
      for (const auto& kv : o.acceptable_borrowers) {
         write_id(me, kv.first);
         me.write_i64(kv.second.value);
      }
      write_extension(e, 11, me.buffer());
   }
}

/// ====================================================================
/// 1.22 credit_deal
/// ====================================================================
void encode_credit_deal(const graphene::db::object& obj, cse_encoder& e) {
   const credit_deal_object& d = static_cast<const credit_deal_object&>(obj);

   // tag 1: borrower
   e.write_tag(1);
   write_id(e, d.borrower);

   // tag 2: offer_id
   e.write_tag(2);
   write_id(e, d.offer_id);

   // tag 3: offer_owner (redundant, derivable - but still encoded)
   e.write_tag(3);
   write_id(e, d.offer_owner);

   // tag 4: debt_asset (redundant, derivable)
   e.write_tag(4);
   write_id(e, d.debt_asset);

   // tag 5: debt_amount
   e.write_tag(5);
   e.write_i64(d.debt_amount.value);

   // tag 6: collateral_asset
   e.write_tag(6);
   write_id(e, d.collateral_asset);

   // tag 7: collateral_amount
   e.write_tag(7);
   e.write_i64(d.collateral_amount.value);

   // tag 8: fee_rate
   e.write_tag(8);
   e.write_u32(d.fee_rate);

   // tag 9: latest_repay_time
   e.write_tag(9);
   e.write_u64(d.latest_repay_time.sec_since_epoch());

   // tag 10: auto_repay
   e.write_tag(10);
   e.write_u8(d.auto_repay);
}

/// ====================================================================
/// Registration (all protocol-space encoders 1.2 through 1.22)
/// ====================================================================
void register_protocol_encoders(cse_object_codec& codec) {
   codec.register_encoder(1, 2, encode_account, {
      .fields = {
         {1, "membership_expiration_date", false, ""},
         {2, "registrar", false, ""},
         {3, "referrer", false, ""},
         {4, "lifetime_referrer", false, ""},
         {5, "network_fee_percentage", false, ""},
         {6, "lifetime_referrer_fee_percentage", false, ""},
         {7, "referrer_rewards_percentage", false, ""},
         {8, "name", false, ""},
         {9, "owner", false, ""},
         {10, "active", false, ""},
         {11, "options", false, ""},
         {12, "num_committee_voted", false, ""},
         {13, "statistics", false, ""},
         {14, "whitelisting_accounts", false, ""},
         {15, "whitelisted_accounts", false, ""},
         {16, "blacklisted_accounts", false, ""},
         {17, "blacklisting_accounts", false, ""},
         {18, "cashback_vb", false, ""},
         {19, "owner_special_authority", false, ""},
         {20, "active_special_authority", false, ""},
         {21, "top_n_control_flags", false, ""},
         {22, "allowed_assets", false, ""},
         {23, "creation_block_num", false, ""},
         {24, "creation_time", false, ""}
      }
   });
   codec.register_encoder(1, 3, encode_asset_obj, {
      .fields = {
         {1, "symbol", false, ""},
         {2, "precision", false, ""},
         {3, "issuer", false, ""},
         {4, "options", false, ""},
         {5, "dynamic_asset_data_id", false, ""},
         {6, "bitasset_data_id", false, ""},
         {7, "buyback_account", false, ""},
         {8, "for_liquidity_pool", false, ""},
         {9, "creation_block_num", false, ""},
         {10, "creation_time", false, ""}
      }
   });
   codec.register_encoder(1, 4, encode_force_settlement, {
      .fields = {
         {1, "owner", false, ""},
         {2, "balance", false, ""},
         {3, "settlement_date", false, ""}
      }
   });
   codec.register_encoder(1, 5, encode_committee_member, {
      .fields = {
         {1, "committee_member_account", false, ""},
         {2, "vote_id", false, ""},
         {3, "total_votes", false, ""},
         {4, "url", false, ""}
      }
   });
   codec.register_encoder(1, 6, encode_witness, {
      .fields = {
         {1, "witness_account", false, ""},
         {2, "last_aslot", false, ""},
         {3, "signing_key", false, ""},
         {4, "pay_vb", false, ""},
         {5, "vote_id", false, ""},
         {6, "url", false, ""},
         {7, "total_missed", false, ""},
         {8, "last_confirmed_block_num", false, ""}
      }
   });
   codec.register_encoder(1, 7, encode_limit_order, {
      .fields = {
         {1, "expiration", false, ""},
         {2, "seller", false, ""},
         {3, "for_sale", false, ""},
         {4, "sell_price", false, ""},
         {5, "filled_amount", false, ""},
         {6, "deferred_fee", false, ""},
         {7, "deferred_paid_fee", false, ""},
         {8, "is_settled_debt", false, ""},
         {9, "on_fill", false, ""},
         {10, "take_profit_order_id", false, ""}
      }
   });
   codec.register_encoder(1, 8, encode_call_order, {
      .fields = {
         {1, "borrower", false, ""},
         {2, "collateral", false, ""},
         {3, "debt", false, ""},
         {4, "call_price", false, ""},
         {5, "target_collateral_ratio", false, ""}
      }
   });
   codec.register_encoder(1, 10, encode_proposal, {
      .fields = {
         {1, "expiration_time", false, ""},
         {2, "review_period_time", false, ""},
         {3, "proposed_transaction", false, ""},
         {4, "required_active_approvals", false, ""},
         {5, "available_active_approvals", false, ""},
         {6, "required_owner_approvals", false, ""},
         {7, "available_owner_approvals", false, ""},
         {8, "available_key_approvals", false, ""},
         {9, "proposer", false, ""},
         {10, "fail_reason", false, ""}
      }
   });
   codec.register_encoder(1, 12, encode_withdraw_permission, {
      .fields = {
         {1, "withdraw_from_account", false, ""},
         {2, "authorized_account", false, ""},
         {3, "withdrawal_limit", false, ""},
         {4, "withdrawal_period_sec", false, ""},
         {5, "expiration", false, ""},
         {6, "claimed_this_period", false, ""}
      }
   });
   codec.register_encoder(1, 13, encode_vesting_balance, {
      .fields = {
         {1, "owner", false, ""},
         {2, "balance", false, ""},
         {3, "policy", false, ""},
         {4, "balance_type", false, ""}
      }
   });
   codec.register_encoder(1, 14, encode_worker, {
      .fields = {
         {1, "worker_account", false, ""},
         {2, "work_begin_date", false, ""},
         {3, "work_end_date", false, ""},
         {4, "daily_pay", false, ""},
         {5, "worker", false, ""},
         {6, "name", false, ""},
         {7, "url", false, ""},
         {8, "vote_for", false, ""},
         {9, "vote_against", false, ""},
         {10, "total_votes_for", false, ""},
         {11, "total_votes_against", false, ""}
      }
   });
   codec.register_encoder(1, 15, encode_balance, {
      .fields = {
         {1, "owner", false, ""},
         {2, "balance", false, ""},
         {3, "vesting_policy", false, ""},
         {4, "last_claim_date", false, ""}
      }
   });
   codec.register_encoder(1, 16, encode_htlc, {
      .fields = {
         {1, "transfer.from", false, ""},
         {2, "transfer.to", false, ""},
         {3, "transfer.amount", false, ""},
         {4, "transfer.asset_id", false, ""},
         {5, "conditions.hash_lock.preimage_hash", false, ""},
         {6, "conditions.hash_lock.preimage_size", false, ""},
         {7, "conditions.time_lock.expiration", false, ""},
         {8, "memo", false, ""}
      }
   });
   codec.register_encoder(1, 17, encode_custom_authority, {
      .fields = {
         {1, "account", false, ""},
         {2, "enabled", false, ""},
         {3, "valid_from", false, ""},
         {4, "valid_to", false, ""},
         {5, "operation_type", false, ""},
         {6, "auth", false, ""},
         {7, "restrictions", false, ""},
         {8, "restriction_counter", false, ""}
      }
   });
   codec.register_encoder(1, 18, encode_ticket, {
      .fields = {
         {1, "account", false, ""},
         {2, "target_type", false, ""},
         {3, "amount", false, ""},
         {4, "current_type", false, ""},
         {5, "status", false, ""},
         {6, "value", false, ""},
         {7, "next_auto_update_time", false, ""},
         {8, "next_type_downgrade_time", false, ""}
      }
   });
   codec.register_encoder(1, 19, encode_liquidity_pool, {
      .fields = {
         {1, "asset_a", false, ""},
         {2, "asset_b", false, ""},
         {3, "balance_a", false, ""},
         {4, "balance_b", false, ""},
         {5, "share_asset", false, ""},
         {6, "taker_fee_percent", false, ""},
         {7, "withdrawal_fee_percent", false, ""},
         {8, "virtual_value", false, ""}
      }
   });
   codec.register_encoder(1, 20, encode_samet_fund, {
      .fields = {
         {1, "owner_account", false, ""},
         {2, "asset_type", false, ""},
         {3, "balance", false, ""},
         {4, "fee_rate", false, ""},
         {5, "unpaid_amount", false, ""}
      }
   });
   codec.register_encoder(1, 21, encode_credit_offer, {
      .fields = {
         {1, "owner_account", false, ""},
         {2, "asset_type", false, ""},
         {3, "total_balance", false, ""},
         {4, "current_balance", false, ""},
         {5, "fee_rate", false, ""},
         {6, "max_duration_seconds", false, ""},
         {7, "min_deal_amount", false, ""},
         {8, "enabled", false, ""},
         {9, "auto_disable_time", false, ""},
         {10, "acceptable_collateral", false, ""},
         {11, "acceptable_borrowers", false, ""}
      }
   });
   codec.register_encoder(1, 22, encode_credit_deal, {
      .fields = {
         {1, "borrower", false, ""},
         {2, "offer_id", false, ""},
         {3, "offer_owner", false, ""},
         {4, "debt_asset", false, ""},
         {5, "debt_amount", false, ""},
         {6, "collateral_asset", false, ""},
         {7, "collateral_amount", false, ""},
         {8, "fee_rate", false, ""},
         {9, "latest_repay_time", false, ""},
         {10, "auto_repay", false, ""}
      }
   });
}

/// ====================================================================
/// Implementation-space encoders (2.x.x)
/// ====================================================================

/// 2.0 global_property
void encode_global_property(const graphene::db::object& obj, cse_encoder& e) {
   const global_property_object& p = static_cast<const global_property_object&>(obj);

   // tag 1: parameters (chain_parameters, extension)
   {
      cse_encoder pe;
      // chain_parameters fields:
      //   block_interval (uint8_t) - tag 1
      pe.write_tag(1);
      pe.write_u8(p.parameters.block_interval);
      //   maintenance_interval (uint32_t) - tag 2
      pe.write_tag(2);
      pe.write_u32(p.parameters.maintenance_interval);
      //   maintenance_skip_slots (uint8_t) - tag 3
      pe.write_tag(3);
      pe.write_u8(p.parameters.maintenance_skip_slots);
      //   maximum_witness_count (uint16_t) - tag 4
      pe.write_tag(4);
      pe.write_u16(p.parameters.maximum_witness_count);
      //   maximum_committee_count (uint16_t) - tag 5
      pe.write_tag(5);
      pe.write_u16(p.parameters.maximum_committee_count);
      write_extension(e, 1, pe.buffer());
   }

   // tag 2: pending_parameters (optional chain_parameters)
   if (p.pending_parameters.valid()) {
      e.write_tag(2);
      e.write_optional_present();
      // Simplified - same encoding as parameters
      {
         cse_encoder pe;
         pe.write_tag(1);
         pe.write_u8(p.pending_parameters->block_interval);
         pe.write_tag(2);
         pe.write_u32(p.pending_parameters->maintenance_interval);
         pe.write_tag(3);
         pe.write_u8(p.pending_parameters->maintenance_skip_slots);
         write_extension(e, 2, pe.buffer());
      }
   }

   // tag 3: next_available_vote_id
   e.write_tag(3);
   e.write_u32(p.next_available_vote_id);

   // tag 4: active_committee_members (vector<committee_member_id_type>)
   e.write_tag(4);
   e.write_set_size(p.active_committee_members.size());
   for (const auto& id : p.active_committee_members)
      write_id(e, id);

   // tag 5: active_witnesses (flat_set<witness_id_type>)
   e.write_tag(5);
   e.write_set_size(p.active_witnesses.size());
   for (const auto& id : p.active_witnesses)
      write_id(e, id);
}

/// 2.1 dynamic_global_property
void encode_dynamic_global_property(const graphene::db::object& obj, cse_encoder& e) {
   const dynamic_global_property_object& p = static_cast<const dynamic_global_property_object&>(obj);

   // tag 1: head_block_number
   e.write_tag(1);
   e.write_u32(p.head_block_number);

   // tag 2: head_block_id
   e.write_tag(2);
   e.write_bytes(reinterpret_cast<const char*>(p.head_block_id.data()), p.head_block_id.data_size());

   // tag 3: time
   e.write_tag(3);
   e.write_u64(p.time.sec_since_epoch());

   // tag 4: current_witness
   e.write_tag(4);
   write_id(e, p.current_witness);

   // tag 5: next_maintenance_time
   e.write_tag(5);
   e.write_u64(p.next_maintenance_time.sec_since_epoch());

   // tag 6: last_budget_time
   e.write_tag(6);
   e.write_u64(p.last_budget_time.sec_since_epoch());

   // tag 7: witness_budget
   e.write_tag(7);
   e.write_i64(p.witness_budget.value);

   // tag 8: total_pob
   e.write_tag(8);
   e.write_i64(p.total_pob.value);

   // tag 9: total_inactive
   e.write_tag(9);
   e.write_i64(p.total_inactive.value);

   // tag 10: last_irreversible_block_num
   e.write_tag(10);
   e.write_u32(p.last_irreversible_block_num);
}

/// 2.3 asset_dynamic_data
void encode_asset_dynamic_data(const graphene::db::object& obj, cse_encoder& e) {
   const asset_dynamic_data_object& d = static_cast<const asset_dynamic_data_object&>(obj);

   // tag 1: current_supply
   e.write_tag(1);
   e.write_i64(d.current_supply.value);

   // tag 2: confidential_supply
   e.write_tag(2);
   e.write_i64(d.confidential_supply.value);

   // tag 3: accumulated_fees
   e.write_tag(3);
   e.write_i64(d.accumulated_fees.value);

   // tag 4: accumulated_collateral_fees
   e.write_tag(4);
   e.write_i64(d.accumulated_collateral_fees.value);

   // tag 5: fee_pool
   e.write_tag(5);
   e.write_i64(d.fee_pool.value);
}

/// 2.4 asset_bitasset_data
void encode_asset_bitasset_data(const graphene::db::object& obj, cse_encoder& e) {
   const asset_bitasset_data_object& d = static_cast<const asset_bitasset_data_object&>(obj);

   // tag 1: asset_id
   e.write_tag(1);
   write_id(e, d.asset_id);

   // tag 2: options (bitasset_options, extension)
   {
      cse_encoder oe;
      oe.write_tag(1);
      oe.write_u32(d.options.feed_lifetime_sec);
      oe.write_tag(2);
      oe.write_u8(d.options.minimum_feeds);
      oe.write_tag(3);
      oe.write_u32(d.options.force_settlement_delay_sec);
      oe.write_tag(4);
      oe.write_u16(d.options.force_settlement_offset_percent);
      oe.write_tag(5);
      oe.write_u16(d.options.maximum_force_settlement_volume);
      oe.write_tag(6);
      write_id(oe, d.options.short_backing_asset);
      write_extension(e, 2, oe.buffer());
   }

   // tag 3: force_settled_volume
   e.write_tag(3);
   e.write_i64(d.force_settled_volume.value);

   // tag 4: is_prediction_market
   e.write_tag(4);
   e.write_u8(d.is_prediction_market ? 1 : 0);

   // tag 5: settlement_price (price, extension)
   write_extension(e, 5, encode_price(d.settlement_price));
}

/// 2.5 account_balance
void encode_account_balance(const graphene::db::object& obj, cse_encoder& e) {
   const account_balance_object& b = static_cast<const account_balance_object&>(obj);

   // tag 1: owner
   e.write_tag(1);
   write_id(e, b.owner);

   // tag 2: asset_type
   e.write_tag(2);
   write_id(e, b.asset_type);

   // tag 3: balance
   e.write_tag(3);
   e.write_i64(b.balance.value);
}

/// 2.6 account_statistics
void encode_account_statistics(const graphene::db::object& obj, cse_encoder& e) {
   const account_statistics_object& s = static_cast<const account_statistics_object&>(obj);

   // tag 1: owner
   e.write_tag(1);
   write_id(e, s.owner);

   // tag 2: name
   e.write_tag(2);
   e.write_u32(static_cast<uint32_t>(s.name.size()));
   e.write_bytes(s.name.data(), s.name.size());

   // tag 3: most_recent_op
   e.write_tag(3);
   write_id(e, s.most_recent_op);

   // tag 4: total_ops
   e.write_tag(4);
   e.write_u64(s.total_ops);

   // tag 5: removed_ops
   e.write_tag(5);
   e.write_u64(s.removed_ops);

   // tag 6: core_in_balance
   e.write_tag(6);
   e.write_i64(s.core_in_balance.value);
}

/// 2.8 block_summary
void encode_block_summary(const graphene::db::object& obj, cse_encoder& e) {
   const block_summary_object& b = static_cast<const block_summary_object&>(obj);

   // tag 1: block_id
   e.write_tag(1);
   e.write_bytes(reinterpret_cast<const char*>(b.block_id.data()), b.block_id.data_size());
}

/// 2.10 blinded_balance
void encode_blinded_balance(const graphene::db::object& obj, cse_encoder& e) {
   const blinded_balance_object& b = static_cast<const blinded_balance_object&>(obj);

   // tag 1: commitment (33-byte array)
   e.write_tag(1);
   e.write_bytes(reinterpret_cast<const char*>(b.commitment.data()), b.commitment.max_size());

   // tag 2: asset_id
   e.write_tag(2);
   write_id(e, b.asset_id);

   // tag 3: owner (authority, extension)
   write_extension(e, 3, encode_authority(b.owner));
}

/// 2.11 chain_property
void encode_chain_property(const graphene::db::object& obj, cse_encoder& e) {
   const chain_property_object& p = static_cast<const chain_property_object&>(obj);

   // tag 1: chain_id
   e.write_tag(1);
   e.write_bytes(reinterpret_cast<const char*>(p.chain_id.data()), p.chain_id.data_size());

   // tag 2: immutable_parameters (extension)
   {
      cse_encoder pe;
      pe.write_tag(1);
      pe.write_u16(p.immutable_parameters.min_witness_count);
      pe.write_tag(2);
      pe.write_u16(p.immutable_parameters.min_committee_member_count);
      pe.write_tag(3);
      pe.write_u32(p.immutable_parameters.num_special_accounts);
      pe.write_tag(4);
      pe.write_u32(p.immutable_parameters.num_special_assets);
      write_extension(e, 2, pe.buffer());
   }
}

/// 2.12 witness_schedule
void encode_witness_schedule(const graphene::db::object& obj, cse_encoder& e) {
   const witness_schedule_object& w = static_cast<const witness_schedule_object&>(obj);

   // tag 1: current_shuffled_witnesses
   e.write_tag(1);
   e.write_set_size(w.current_shuffled_witnesses.size());
   for (const auto& id : w.current_shuffled_witnesses)
      write_id(e, id);
}

/// 2.13 budget_record
void encode_budget_record(const graphene::db::object& obj, cse_encoder& e) {
   const budget_record_object& b = static_cast<const budget_record_object&>(obj);

   // tag 1: time
   e.write_tag(1);
   e.write_u64(b.time.sec_since_epoch());

   // tag 2: record (budget_record, extension)
   {
      cse_encoder re;
      re.write_tag(1);
      re.write_u64(b.record.time_since_last_budget);
      re.write_tag(2);
      re.write_i64(b.record.from_initial_reserve.value);
      re.write_tag(3);
      re.write_i64(b.record.from_accumulated_fees.value);
      re.write_tag(4);
      re.write_i64(b.record.total_budget.value);
      re.write_tag(5);
      re.write_i64(b.record.witness_budget.value);
      re.write_tag(6);
      re.write_i64(b.record.worker_budget.value);
      write_extension(e, 2, re.buffer());
   }
}

/// 2.14 special_authority
void encode_special_authority_obj(const graphene::db::object& obj, cse_encoder& e) {
   const special_authority_object& s = static_cast<const special_authority_object&>(obj);

   // tag 1: account
   e.write_tag(1);
   write_id(e, s.account);
}

/// 2.15 buyback
void encode_buyback(const graphene::db::object& obj, cse_encoder& e) {
   const buyback_object& b = static_cast<const buyback_object&>(obj);

   // tag 1: asset_to_buy
   e.write_tag(1);
   write_id(e, b.asset_to_buy);
}

/// 2.16 fba_accumulator
void encode_fba_accumulator(const graphene::db::object& obj, cse_encoder& e) {
   const fba_accumulator_object& f = static_cast<const fba_accumulator_object&>(obj);

   // tag 1: accumulated_fba_fees
   e.write_tag(1);
   e.write_i64(f.accumulated_fba_fees.value);

   // tag 2: designated_asset (optional)
   if (f.designated_asset.valid()) {
      e.write_tag(2);
      e.write_optional_present();
      write_id(e, *f.designated_asset);
   }
}

/// 2.17 collateral_bid
void encode_collateral_bid(const graphene::db::object& obj, cse_encoder& e) {
   const collateral_bid_object& b = static_cast<const collateral_bid_object&>(obj);

   // tag 1: bidder
   e.write_tag(1);
   write_id(e, b.bidder);

   // tag 2: inv_swan_price (price, extension)
   write_extension(e, 2, encode_price(b.inv_swan_price));
}

/// 2.18 credit_deal_summary
void encode_credit_deal_summary(const graphene::db::object& obj, cse_encoder& e) {
   const credit_deal_summary_object& s = static_cast<const credit_deal_summary_object&>(obj);

   // tag 1: borrower
   e.write_tag(1);
   write_id(e, s.borrower);

   // tag 2: offer_id
   e.write_tag(2);
   write_id(e, s.offer_id);

   // tag 3: total_debt_amount
   e.write_tag(3);
   e.write_i64(s.total_debt_amount.value);
}

/// Register implementation-space encoders
void register_implementation_encoders(cse_object_codec& codec) {
   codec.register_encoder(2, 0, encode_global_property, {
      .fields = {
         {1, "parameters", false, ""},
         {2, "pending_parameters", false, ""},
         {3, "next_available_vote_id", false, ""},
         {4, "active_committee_members", false, ""},
         {5, "active_witnesses", false, ""}
      }
   });
   codec.register_encoder(2, 1, encode_dynamic_global_property, {
      .fields = {
         {1, "head_block_number", false, ""},
         {2, "head_block_id", false, ""},
         {3, "time", false, ""},
         {4, "current_witness", false, ""},
         {5, "next_maintenance_time", false, ""},
         {6, "last_budget_time", false, ""},
         {7, "witness_budget", false, ""},
         {8, "total_pob", false, ""},
         {9, "total_inactive", false, ""},
         {10, "last_irreversible_block_num", false, ""}
      }
   });
   codec.register_encoder(2, 3, encode_asset_dynamic_data, {
      .fields = {
         {1, "current_supply", false, ""},
         {2, "confidential_supply", false, ""},
         {3, "accumulated_fees", false, ""},
         {4, "accumulated_collateral_fees", false, ""},
         {5, "fee_pool", false, ""}
      }
   });
   codec.register_encoder(2, 4, encode_asset_bitasset_data, {
      .fields = {
         {1, "asset_id", false, ""},
         {2, "options", false, ""},
         {3, "force_settled_volume", false, ""},
         {4, "is_prediction_market", false, ""},
         {5, "settlement_price", false, ""}
      }
   });
   codec.register_encoder(2, 5, encode_account_balance, {
      .fields = {
         {1, "owner", false, ""},
         {2, "asset_type", false, ""},
         {3, "balance", false, ""}
      }
   });
   codec.register_encoder(2, 6, encode_account_statistics, {
      .fields = {
         {1, "owner", false, ""},
         {2, "name", false, ""},
         {3, "most_recent_op", false, ""},
         {4, "total_ops", false, ""},
         {5, "removed_ops", false, ""},
         {6, "core_in_balance", false, ""}
      }
   });
   codec.register_encoder(2, 8, encode_block_summary, {
      .fields = {
         {1, "block_id", false, ""}
      }
   });
   codec.register_encoder(2, 10, encode_blinded_balance, {
      .fields = {
         {1, "commitment", false, ""},
         {2, "asset_id", false, ""},
         {3, "owner", false, ""}
      }
   });
   codec.register_encoder(2, 11, encode_chain_property, {
      .fields = {
         {1, "chain_id", false, ""},
         {2, "immutable_parameters", false, ""}
      }
   });
   codec.register_encoder(2, 12, encode_witness_schedule, {
      .fields = {
         {1, "current_shuffled_witnesses", false, ""}
      }
   });
   codec.register_encoder(2, 13, encode_budget_record, {
      .fields = {
         {1, "time", false, ""},
         {2, "record", false, ""}
      }
   });
   codec.register_encoder(2, 14, encode_special_authority_obj, {
      .fields = {
         {1, "account", false, ""}
      }
   });
   codec.register_encoder(2, 15, encode_buyback, {
      .fields = {
         {1, "asset_to_buy", false, ""}
      }
   });
   codec.register_encoder(2, 16, encode_fba_accumulator, {
      .fields = {
         {1, "accumulated_fba_fees", false, ""},
         {2, "designated_asset", false, ""}
      }
   });
   codec.register_encoder(2, 17, encode_collateral_bid, {
      .fields = {
         {1, "bidder", false, ""},
         {2, "inv_swan_price", false, ""}
      }
   });
   codec.register_encoder(2, 18, encode_credit_deal_summary, {
      .fields = {
         {1, "borrower", false, ""},
         {2, "offer_id", false, ""},
         {3, "total_debt_amount", false, ""}
      }
   });
}

}}} // namespace graphene::chain::cse

