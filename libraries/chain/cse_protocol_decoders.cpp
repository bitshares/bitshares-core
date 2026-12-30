/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 canonical object decoders for protocol space (1.x.x), §2.3 rule 1.
 *
 * Each decoder parses canonical body bytes and constructs a live database
 * object. Decoders read fields in tag order, matching the encoder.
 *
 * Note: Only a subset of object types have decoders implemented. Unsupported
 * types are skipped during snapshot application with a warning.
 */

#include <graphene/chain/cse_object_decoder.hpp>
#include <graphene/chain/cse_encoding.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/market_object.hpp>
#include <graphene/chain/witness_object.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/asset_ops.hpp>
#include <graphene/protocol/market.hpp>

#include <fc/exception/exception.hpp>

namespace graphene { namespace chain { namespace cse {

namespace {

/// ---- Helper: read a u8 from const vector<char> -------------------------
uint8_t read_u8(const std::vector<char>& body, size_t& offset) {
   if (offset + 1 > body.size())
      FC_THROW_EXCEPTION(fc::assert_exception, "truncated u8 in CSE body");
   return static_cast<uint8_t>(body[offset++]);
}

/// ---- Helper: read a u16 -------------------------------------------------
uint16_t read_u16(const std::vector<char>& body, size_t& offset) {
   if (offset + 2 > body.size())
      FC_THROW_EXCEPTION(fc::assert_exception, "truncated u16 in CSE body");
   uint16_t v = static_cast<uint8_t>(body[offset++]);
   v |= static_cast<uint16_t>(static_cast<uint8_t>(body[offset++]) << 8);
   return v;
}

/// ---- Helper: read a u32 -----------------------------------------------
uint32_t read_u32(const std::vector<char>& body, size_t& offset) {
   if (offset + 4 > body.size())
      FC_THROW_EXCEPTION(fc::assert_exception, "truncated u32 in CSE body");
   uint32_t v = 0;
   for (int i = 0; i < 4; ++i)
      v |= static_cast<uint32_t>(static_cast<uint8_t>(body[offset++])) << (8 * i);
   return v;
}

/// ---- Helper: read a u64 -----------------------------------------------
uint64_t read_u64(const std::vector<char>& body, size_t& offset) {
   if (offset + 8 > body.size())
      FC_THROW_EXCEPTION(fc::assert_exception, "truncated u64 in CSE body");
   uint64_t v = 0;
   for (int i = 0; i < 8; ++i)
      v |= static_cast<uint64_t>(static_cast<uint8_t>(body[offset++])) << (8 * i);
   return v;
}

/// ---- Helper: read i64 -------------------------------------------------
int64_t read_i64(const std::vector<char>& body, size_t& offset) {
   return static_cast<int64_t>(read_u64(body, offset));
}

/// ---- Helper: read a strongly-typed object ID ---------------------------
void read_id(const std::vector<char>& body, size_t& offset,
             uint8_t& space, uint8_t& type, uint64_t& instance) {
   if (offset + 10 > body.size())
      FC_THROW_EXCEPTION(fc::assert_exception, "truncated object ID in CSE body");
   space = static_cast<uint8_t>(body[offset++]);
   type = static_cast<uint8_t>(body[offset++]);
   instance = 0;
   for (int i = 0; i < 8; ++i)
      instance |= static_cast<uint64_t>(static_cast<uint8_t>(body[offset++])) << (8 * i);
}

/// ---- Helper: read an authority ----------------------------------------
authority read_authority(const std::vector<char>& body, size_t& offset) {
   authority auth;
   uint8_t num_tags = read_u8(body, offset);
   (void)num_tags;
   // tag 1: weight_threshold
   auth.weight_threshold = read_u32(body, offset);
   // tag 2: account_auths
   uint64_t num_accounts = read_u64(body, offset);
   for (uint64_t i = 0; i < num_accounts; ++i) {
      uint8_t space, type;
      uint64_t instance;
      read_id(body, offset, space, type, instance);
      uint16_t weight = read_u16(body, offset);
      auth.account_auths.insert(std::make_pair(object_id_type(space, type, instance), weight));
   }
   // tag 3: key_auths
   uint64_t num_keys = read_u64(body, offset);
   for (uint64_t i = 0; i < num_keys; ++i) {
      public_key_type key;
      std::memcpy(key.key_data.data(), body.data() + offset, 33);
      offset += 33;
      uint16_t weight = read_u16(body, offset);
      auth.key_auths.insert(std::make_pair(key, weight));
   }
   // tag 4: address_auths
   uint64_t num_addrs = read_u64(body, offset);
   for (uint64_t i = 0; i < num_addrs; ++i) {
      address addr;
      std::memcpy(addr.addr.data(), body.data() + offset, 20);
      offset += 20;
      uint16_t weight = read_u16(body, offset);
      auth.address_auths.insert(std::make_pair(addr, weight));
   }
   return auth;
}

/// ---- Helper: read a price ---------------------------------------------
price read_price(const std::vector<char>& body, size_t& offset) {
   price p;
   uint8_t num_tags = read_u8(body, offset);
   (void)num_tags;
   // tag 1: base
   p.base.amount.value = read_i64(body, offset);
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, offset, s, t, inst);
      p.base.asset_id = object_id_type(s, t, inst);
   }
   // tag 2: quote
   p.quote.amount.value = read_i64(body, offset);
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, offset, s, t, inst);
      p.quote.asset_id = object_id_type(s, t, inst);
   }
   return p;
}

/// ---- Helper: read an optional object ID -------------------------------
bool read_optional_id(const std::vector<char>& body, size_t& offset,
                      object_id_type& id) {
   uint8_t present = read_u8(body, offset);
   if (!present) return false;
   uint8_t space, type;
   uint64_t instance;
   read_id(body, offset, space, type, instance);
   id = object_id_type(space, type, instance);
   return true;
}

/// ---- Helper: read a string --------------------------------------------
std::string read_string(const std::vector<char>& body, size_t& offset) {
   uint32_t len = read_u32(body, offset);
   if (offset + len > body.size())
      FC_THROW_EXCEPTION(fc::assert_exception, "truncated string in CSE body");
   std::string s(body.data() + offset, len);
   offset += len;
   return s;
}

/// ---- Helper: read a flat_set of object IDs ----------------------------
template<typename IDType>
void read_id_set(const std::vector<char>& body, size_t& offset,
                 flat_set<IDType>& out) {
   uint64_t count = read_u64(body, offset);
   for (uint64_t i = 0; i < count; ++i) {
      uint8_t space, type;
      uint64_t instance;
      read_id(body, offset, space, type, instance);
      out.insert(IDType(object_id_type(space, type, instance)));
   }
}

} // anonymous namespace

/// ====================================================================
/// 1.2 account
/// ====================================================================
std::unique_ptr<graphene::db::object> decode_account(
   const std::vector<char>& body,
   uint8_t space, uint8_t type, uint64_t instance) {
   auto obj = std::make_unique<account_object>();
   obj->id = object_id_type(space, type, instance);
   auto& a = static_cast<account_object&>(*obj);
   size_t off = 0;
   // tag 1: membership_expiration_date
   if (body[off++] != 1) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.membership_expiration_date = time_point_sec(read_u64(body, off));
   // tag 2: registrar
   if (body[off++] != 2) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      a.registrar = object_id<1, 2>(object_id_type(s, t, inst));
   }
   // tag 3: referrer
   if (body[off++] != 3) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      a.referrer = object_id<1, 2>(object_id_type(s, t, inst));
   }
   // tag 4: lifetime_referrer
   if (body[off++] != 4) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      a.lifetime_referrer = object_id<1, 2>(object_id_type(s, t, inst));
   }
   // tag 5: network_fee_percentage
   if (body[off++] != 5) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.network_fee_percentage = read_u16(body, off);
   // tag 6: lifetime_referrer_fee_percentage
   if (body[off++] != 6) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.lifetime_referrer_fee_percentage = read_u16(body, off);
   // tag 7: referrer_rewards_percentage
   if (body[off++] != 7) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.referrer_rewards_percentage = read_u16(body, off);
   // tag 8: name
   if (body[off++] != 8) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.name = read_string(body, off);
   // tag 9: owner authority
   if (body[off++] != 9) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.owner = read_authority(body, off);
   // tag 10: active authority
   if (body[off++] != 10) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.active = read_authority(body, off);
   // tag 11: options (account_options)
   if (body[off++] != 11) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t num_tags = body[off++];
      (void)num_tags;
      for (uint8_t t = 0; t < num_tags; ++t) {
         uint16_t opt_tag = read_u16(body, off);
         uint16_t opt_len = read_u16(body, off);
         size_t opt_end = off + opt_len;
         switch (opt_tag) {
            case 1: { // memo_key
               std::memcpy(a.options.memo_key.key_data.data(), body.data() + off, 33);
               off += 33;
               break;
            }
            case 2: { // voting_account
               uint8_t s, t;
               uint64_t inst;
               read_id(body, off, s, t, inst);
               a.options.voting_account = object_id_type(s, t, inst);
               break;
            }
            case 3: // num_witness
               a.options.num_witness = read_u16(body, off);
               break;
            case 4: // num_committee
               a.options.num_committee = read_u16(body, off);
               break;
            case 5: { // votes
               uint64_t count = read_u64(body, off);
               for (uint64_t i = 0; i < count; ++i) {
                  uint64_t inst = read_u64(body, off);
                  a.options.votes.insert(vote_id_type(static_cast<vote_id_type::vote_type>(inst)));
               }
               break;
            }
            default:
               FC_THROW_EXCEPTION(fc::assert_exception, "unknown account_options tag");
         }
         off = opt_end;
      }
   }
   // tag 12: num_committee_voted
   if (body[off++] != 12) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.num_committee_voted = read_u16(body, off);
   // tag 13: statistics
   if (body[off++] != 13) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      a.statistics = object_id<2, 6>(object_id_type(s, t, inst));
   }
   // tag 14: whitelisting_accounts
   if (body[off++] != 14) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   read_id_set<object_id<1, 2>>(body, off, a.whitelisting_accounts);
   // tag 15: whitelisted_accounts
   if (body[off++] != 15) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint64_t count = read_u64(body, off);
      for (uint64_t i = 0; i < count; ++i) {
         uint8_t s, t;
         uint64_t inst;
         read_id(body, off, s, t, inst);
         a.whitelisted_accounts.insert(object_id<1, 2>(object_id_type(s, t, inst)));
      }
   }
   // tag 16: blacklisted_accounts
   if (body[off++] != 16) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint64_t count = read_u64(body, off);
      for (uint64_t i = 0; i < count; ++i) {
         uint8_t s, t;
         uint64_t inst;
         read_id(body, off, s, t, inst);
         a.blacklisted_accounts.insert(object_id<1, 2>(object_id_type(s, t, inst)));
      }
   }
   // tag 17: blacklisting_accounts
   if (body[off++] != 17) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   read_id_set<object_id<1, 2>>(body, off, a.blacklisting_accounts);
   // tag 18: cashback_vb (optional)
   if (body[off++] != 18) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      object_id_type tmp_id;
      read_optional_id(body, off, tmp_id);
      a.cashback_vb = object_id<1, 13>(tmp_id);
    }
   // tag 19: owner_special_authority
   if (body[off++] != 19) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t variant_tag = body[off++];
      if (variant_tag == 1) {
         uint8_t sub_tag = body[off++];
         if (sub_tag == 1) { // top_holders_special_authority
            uint8_t asset_tag = body[off++];
            (void)asset_tag;
            uint8_t s, t;
            uint64_t inst;
            read_id(body, off, s, t, inst);
            a.owner_special_authority.get<top_holders_special_authority>().asset = object_id_type(s, t, inst);
            uint8_t num_tag = body[off++];
            (void)num_tag;
            a.owner_special_authority.get<top_holders_special_authority>().num_top_holders = body[off++];
         }
      }
   }
   // tag 20: active_special_authority
   if (body[off++] != 20) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t variant_tag = body[off++];
      if (variant_tag == 1) {
         uint8_t sub_tag = body[off++];
         if (sub_tag == 1) {
            uint8_t s, t;
            uint64_t inst;
            read_id(body, off, s, t, inst);
            a.active_special_authority.get<top_holders_special_authority>().asset = object_id_type(s, t, inst);
            uint8_t num_tag = body[off++];
            (void)num_tag;
            a.active_special_authority.get<top_holders_special_authority>().num_top_holders = body[off++];
         }
      }
   }
   // tag 21: top_n_control_flags
   if (body[off++] != 21) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.top_n_control_flags = body[off++];
   // tag 22: allowed_assets (optional flat_set)
   if (body[off++] != 22) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t present = body[off++];
      if (present) {
         uint64_t count = read_u64(body, off);
         for (uint64_t i = 0; i < count; ++i) {
            uint8_t s, t;
            uint64_t inst;
            read_id(body, off, s, t, inst);
            a.allowed_assets->insert(object_id<1, 3>(object_id_type(s, t, inst)));
         }
      }
   }
   // tag 23: creation_block_num
   if (body[off++] != 23) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.creation_block_num = read_u32(body, off);
   // tag 24: creation_time
   if (body[off++] != 24) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.creation_time = time_point_sec(read_u64(body, off));
   return obj;
}

/// Register all protocol-space decoders

/// ====================================================================
/// 1.3 asset
/// ====================================================================
std::unique_ptr<graphene::db::object> decode_asset(
   const std::vector<char>& body,
   uint8_t space, uint8_t type, uint64_t instance) {
   auto obj = std::make_unique<asset_object>();
   obj->id = object_id_type(space, type, instance);
   auto& a = static_cast<asset_object&>(*obj);
   size_t off = 0;
   // tag 1: symbol
   if (body[off++] != 1) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.symbol = read_string(body, off);
   // tag 2: precision
   if (body[off++] != 2) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.precision = body[off++];
   // tag 3: issuer
   if (body[off++] != 3) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      a.issuer = object_id_type(s, t, inst);
   }
   // tag 4: options
   if (body[off++] != 4) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t num_tags = body[off++];
      (void)num_tags;
      for (uint8_t t = 0; t < num_tags; ++t) {
         uint16_t opt_tag = read_u16(body, off);
         uint16_t opt_len = read_u16(body, off);
         size_t opt_end = off + opt_len;
         switch (opt_tag) {
            case 1: // max_supply
               a.options.max_supply.value = read_i64(body, off);
               break;
            case 2: // market_fee_percent
               a.options.market_fee_percent = read_u16(body, off);
               break;
            case 3: // max_market_fee
               a.options.max_market_fee.value = read_i64(body, off);
               break;
            case 4: // issuer_permissions
               a.options.issuer_permissions = read_u16(body, off);
               break;
            case 5: // flags
               a.options.flags = read_u16(body, off);
               break;
            case 6: // core_exchange_rate
               a.options.core_exchange_rate = read_price(body, off);
               break;
            case 7: { // whitelist_authorities
               uint64_t count = read_u64(body, off);
               for (uint64_t i = 0; i < count; ++i) {
                  uint8_t s, t;
                  uint64_t inst;
                  read_id(body, off, s, t, inst);
                  a.options.whitelist_authorities.insert(object_id<1, 2>(object_id_type(s, t, inst)));
               }
               break;
            }
            case 8: { // blacklist_authorities
               uint64_t count = read_u64(body, off);
               for (uint64_t i = 0; i < count; ++i) {
                  uint8_t s, t;
                  uint64_t inst;
                  read_id(body, off, s, t, inst);
                  a.options.blacklist_authorities.insert(object_id<1, 2>(object_id_type(s, t, inst)));
               }
               break;
            }
            case 9: { // whitelist_markets
               uint64_t count = read_u64(body, off);
               for (uint64_t i = 0; i < count; ++i) {
                  uint8_t s, t;
                  uint64_t inst;
                  read_id(body, off, s, t, inst);
                  a.options.whitelist_markets.insert(object_id<1, 3>(object_id_type(s, t, inst)));
               }
               break;
            }
            case 10: { // blacklist_markets
               uint64_t count = read_u64(body, off);
               for (uint64_t i = 0; i < count; ++i) {
                  uint8_t s, t;
                  uint64_t inst;
                  read_id(body, off, s, t, inst);
                  a.options.blacklist_markets.insert(object_id<1, 3>(object_id_type(s, t, inst)));
               }
               break;
            }
            case 11: // description
               a.options.description = read_string(body, off);
               break;
            default:
               FC_THROW_EXCEPTION(fc::assert_exception, "unknown asset_options tag");
         }
         off = opt_end;
      }
   }
   // tag 5: dynamic_asset_data_id
   if (body[off++] != 5) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      a.dynamic_asset_data_id = object_id<2, 3>(object_id_type(s, t, inst));
   }
   // tag 6: bitasset_data_id (optional)
   if (body[off++] != 6) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      object_id_type tmp_id;
      read_optional_id(body, off, tmp_id);
      a.bitasset_data_id = object_id<2, 4>(tmp_id);
    }
   // tag 7: buyback_account (optional)
   if (body[off++] != 7) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      object_id_type tmp_id;
      read_optional_id(body, off, tmp_id);
      a.buyback_account = object_id<1, 2>(tmp_id);
    }
   // tag 8: for_liquidity_pool (optional)
   if (body[off++] != 8) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      object_id_type tmp_id;
      read_optional_id(body, off, tmp_id);
      a.for_liquidity_pool = object_id<1, 19>(tmp_id);
    }
   // tag 9: creation_block_num
   if (body[off++] != 9) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.creation_block_num = read_u32(body, off);
   // tag 10: creation_time
   if (body[off++] != 10) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   a.creation_time = time_point_sec(read_u64(body, off));
   return obj;
}

/// Register remaining protocol decoders
void register_protocol_decoders(cse_object_decoder_registry& registry) {
   registry.register_decoder(1, 2, decode_account);
   registry.register_decoder(1, 3, decode_asset);
}

/// ====================================================================
/// 1.4 force_settlement
/// ====================================================================
std::unique_ptr<graphene::db::object> decode_force_settlement(
   const std::vector<char>& body,
   uint8_t space, uint8_t type, uint64_t instance) {
   auto obj = std::make_unique<force_settlement_object>();
   obj->id = object_id_type(space, type, instance);
   auto& f = static_cast<force_settlement_object&>(*obj);
   size_t off = 0;
   // tag 1: owner
   if (body[off++] != 1) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t s, t;
      uint64_t inst;
      read_id(body, off, s, t, inst);
      f.owner = object_id<1, 2>(object_id_type(s, t, inst));
   }
   // tag 2: balance (asset)
   if (body[off++] != 2) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   {
      uint8_t inner_tag = body[off++];
      (void)inner_tag;
      uint16_t inner_len = read_u16(body, off);
      size_t inner_end = off + inner_len;
      f.balance.amount.value = read_i64(body, off);
      {
         uint8_t s, t;
         uint64_t inst;
         read_id(body, off, s, t, inst);
         f.balance.asset_id = object_id<1, 3>(object_id_type(s, t, inst));
      }
      off = inner_end;
   }
   // tag 3: settlement_date
   if (body[off++] != 3) FC_THROW_EXCEPTION(fc::assert_exception, "bad tag");
   f.settlement_date = time_point_sec(read_u64(body, off));
   return obj;
}

}}} // namespace graphene::chain::cse
