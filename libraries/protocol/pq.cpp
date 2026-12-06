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
#include <graphene/protocol/pq.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/pq_canary.hpp>
#include <graphene/protocol/pq_pending_change.hpp>
#include <graphene/protocol/pq_witness.hpp>
#include <graphene/protocol/pq_recovery.hpp>

#include <fc/io/raw.hpp>
#include <fc/uint128.hpp>

#include <algorithm>

namespace graphene { namespace protocol {

bool is_pq_commitment( const public_key_type& key )
{
   const uint8_t prefix = static_cast<uint8_t>( key.key_data[0] );
   return prefix > fc::pq::commitment_prefix_base && prefix <= fc::pq::commitment_prefix_base + 0x0f;
}

fc::optional<fc::pq::scheme> pq_commitment_scheme( const public_key_type& key )
{
   if( !is_pq_commitment( key ) )
      return {};
   const uint8_t id = static_cast<uint8_t>( key.key_data[0] ) - fc::pq::commitment_prefix_base;
   if( !fc::pq::is_supported( id ) )
      return {};
   return static_cast<fc::pq::scheme>( id );
}

public_key_type pq_commitment_key( const fc::pq::public_key& key )
{
   FC_ASSERT( key.valid(), "Empty post-quantum public key" );
   const auto c = key.commitment();
   fc::ecc::public_key_data data;
   FC_ASSERT( c.size() == data.size() );
   std::copy( c.begin(), c.end(), data.data() );
   return public_key_type( data );
}

void pq_signature::validate()const
{
   FC_ASSERT( public_key.valid() && signature.valid(), "Empty post-quantum key or signature" );
   FC_ASSERT( public_key.get_scheme() == signature.get_scheme(),
              "Post-quantum key and signature use different schemes" );
   FC_ASSERT( extensions.empty(), "pq_signature extensions must be empty" );
}

fc::optional<public_key_type> pq_signature::provided_key( const digest_type& digest,
                                                          const flat_set<uint8_t>& disabled_schemes )const
{
   validate();
   if( disabled_schemes.count( static_cast<uint8_t>( public_key.get_scheme() ) ) )
      return {};
   // fc::pq::public_key::verify runs both pinned verifiers and treats a disagreement as invalid
   if( !public_key.verify( digest, signature ) )
      return {};
   return pq_commitment_key( public_key );
}

namespace {
   bool key_counts_for_family( const public_key_type& key, fc::pq::family fam )
   {
      if( !is_pq_commitment( key ) )
         return true;   // secp256k1: neither post-quantum family, counts towards both
      const auto s = pq_commitment_scheme( key );
      if( !s )
         return false;  // reserved id: no signature can provide it under this node's rules
      return fc::pq::get_scheme_info( *s ).fam == fam;
   }

   bool satisfiable( const authority& auth, fc::pq::family fam, const authority_lookup& get_active,
                     uint32_t depth, uint32_t max_depth )
   {
      uint64_t weight = 0;
      for( const auto& k : auth.key_auths )
         if( key_counts_for_family( k.first, fam ) )
            weight += k.second;
      for( const auto& a : auth.address_auths )   // hashes of secp256k1 keys
         weight += a.second;
      for( const auto& a : auth.account_auths )
      {
         if( weight >= auth.weight_threshold )
            break;
         if( depth >= max_depth )
         {
            weight += a.second;   // unknown beyond the limit: assume it can (conservative)
            continue;
         }
         const authority* sub = get_active( a.first );
         if( sub == nullptr || satisfiable( *sub, fam, get_active, depth + 1, max_depth ) )
            weight += a.second;   // missing account: also conservative
      }
      return weight >= auth.weight_threshold;
   }
}

bool can_be_satisfied_by_family( const authority& auth, fc::pq::family fam,
                                 const authority_lookup& get_active, uint32_t max_depth )
{
   return satisfiable( auth, fam, get_active, 0, max_depth );
}

namespace {
   bool ecdsa_satisfiable( const authority& auth, const authority_lookup& get_active, uint32_t depth,
                           uint32_t max_depth )
   {
      uint64_t weight = 0;
      for( const auto& k : auth.key_auths )
         if( !is_pq_commitment( k.first ) )
            weight += k.second;
      for( const auto& a : auth.address_auths )   // hashes of secp256k1 keys
         weight += a.second;
      for( const auto& a : auth.account_auths )
      {
         if( weight >= auth.weight_threshold )
            break;
         const authority* sub = depth < max_depth ? get_active( a.first ) : nullptr;
         if( sub == nullptr || ecdsa_satisfiable( *sub, get_active, depth + 1, max_depth ) )
            weight += a.second;   // beyond the limit or missing: assume it can (conservative)
      }
      return weight >= auth.weight_threshold;
   }
}

bool can_be_satisfied_by_ecdsa( const authority& auth, const authority_lookup& get_active, uint32_t max_depth )
{
   return ecdsa_satisfiable( auth, get_active, 0, max_depth );
}

bool is_dual_family_authority( const authority& auth, const authority_lookup& get_active, uint32_t max_depth )
{
   if( auth.weight_threshold == 0 )
      return false;
   return !can_be_satisfied_by_family( auth, fc::pq::family::lattice, get_active, max_depth )
       && !can_be_satisfied_by_family( auth, fc::pq::family::hash_based, get_active, max_depth );
}

namespace {
   bool is_disabled_key( const public_key_type& key, const flat_set<uint8_t>& disabled_schemes )
   {
      if( !is_pq_commitment( key ) )
         return false;
      const auto s = pq_commitment_scheme( key );
      return s.valid() && disabled_schemes.count( static_cast<uint8_t>( *s ) );
   }
}

fc::optional<authority> pq_remaining_family_authority( const authority& auth,
                                                       const flat_set<uint8_t>& disabled_schemes,
                                                       const authority_lookup& get_active, uint32_t max_depth )
{
   if( disabled_schemes.empty() || !is_dual_family_authority( auth, get_active, max_depth ) )
      return {};
   const auto disabled_family =
         fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( *disabled_schemes.begin() ) ).fam;
   authority reduced = auth;
   uint64_t removed = 0;
   for( const auto& k : auth.key_auths )
      if( is_disabled_key( k.first, disabled_schemes ) )
      {
         removed += k.second;
         reduced.key_auths.erase( k.first );
      }
   if( removed == 0 )
      return {};
   // A dual-family authority cannot be reached by one family, so removed < threshold
   reduced.weight_threshold = removed >= auth.weight_threshold
                              ? 1 : static_cast<uint32_t>( auth.weight_threshold - removed );
   if( can_be_satisfied_by_family( reduced, disabled_family, get_active, max_depth ) )
      return {};
   return reduced;
}

bool pq_authority_needs_disabled_scheme( const authority& auth, const flat_set<uint8_t>& disabled_schemes )
{
   bool has_disabled = false;
   uint64_t weight = 0;
   for( const auto& k : auth.key_auths )
   {
      if( is_disabled_key( k.first, disabled_schemes ) )
         has_disabled = true;
      else
         weight += k.second;
   }
   if( !has_disabled )
      return false;
   for( const auto& a : auth.address_auths )
      weight += a.second;
   for( const auto& a : auth.account_auths )
      weight += a.second;
   return weight < auth.weight_threshold;
}

share_type pq_signature_fee( const std::map<fc::pq::scheme, uint32_t>& signatures_per_scheme,
                             const pq_fee_parameters& params )
{
   fc::uint128_t total = 0;
   for( const auto& entry : signatures_per_scheme )
   {
      const auto itr = params.fee_per_signature.find( static_cast<uint8_t>( entry.first ) );
      const share_type per = itr != params.fee_per_signature.end() ? itr->second : params.default_fee;
      FC_ASSERT( per >= 0, "Negative post-quantum signature fee" );
      total += fc::uint128_t( per.value ) * entry.second;
   }
   FC_ASSERT( total <= fc::uint128_t( GRAPHENE_MAX_SHARE_SUPPLY ), "Post-quantum signature fee overflow" );
   return static_cast<int64_t>( total );
}

void validate_pq_fee_cap( const pq_fee_parameters& params, share_type transfer_fee )
{
   FC_ASSERT( transfer_fee >= 0, "Negative transfer fee" );
   const fc::uint128_t cap = fc::uint128_t( transfer_fee.value ) * pq_signature_fee_cap_multiplier;
   FC_ASSERT( params.default_fee >= 0 && fc::uint128_t( params.default_fee.value ) <= cap,
              "Default post-quantum signature fee ${f} exceeds ${k} x transfer fee ${t} (BSIP PQ-B section 6)",
              ("f", params.default_fee)("k", pq_signature_fee_cap_multiplier)("t", transfer_fee) );
   for( const auto& f : params.fee_per_signature )
      FC_ASSERT( f.second >= 0 && fc::uint128_t( f.second.value ) <= cap,
                 "Post-quantum signature fee ${f} of scheme ${id} exceeds ${k} x transfer fee ${t} "
                 "(BSIP PQ-B section 6)",
                 ("f", f.second)("id", f.first)("k", pq_signature_fee_cap_multiplier)("t", transfer_fee) );
}

void pq_chain_options::validate()const
{
   FC_ASSERT( signature_fees.default_fee >= 0 && signature_fees.default_fee <= GRAPHENE_MAX_SHARE_SUPPLY,
              "Invalid default post-quantum signature fee" );
   for( const auto& f : signature_fees.fee_per_signature )
   {
      FC_ASSERT( fc::pq::is_supported( f.first ), "Unknown post-quantum scheme id ${id} in signature fees",
                 ("id", f.first) );
      FC_ASSERT( f.second >= 0 && f.second <= GRAPHENE_MAX_SHARE_SUPPLY, "Invalid post-quantum signature fee" );
   }
   bool lattice_disabled = false;
   bool hash_disabled = false;
   for( const auto id : disabled_pq_schemes )
   {
      FC_ASSERT( fc::pq::is_supported( id ), "Unknown post-quantum scheme id ${id} in disabled_pq_schemes",
                 ("id", id) );
      if( fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( id ) ).fam == fc::pq::family::lattice )
         lattice_disabled = true;
      else
         hash_disabled = true;
   }
   FC_ASSERT( !( lattice_disabled && hash_disabled ),
              "At most one post-quantum family may contain disabled schemes (BSIP PQ-B section 2)" );
   FC_ASSERT( max_pq_signatures_per_trx > 0, "max_pq_signatures_per_trx must be positive" );
   FC_ASSERT( maximum_transaction_signature_size > 0, "maximum_transaction_signature_size must be positive" );
}

void validate_pq_options_change( const fc::optional<pq_chain_options>& current,
                                 const fc::optional<pq_chain_options>& proposed )
{
   if( !proposed.valid() )
      return;
   for( const auto id : proposed->disabled_pq_schemes )
   {
      if( !fc::pq::is_supported( id ) )
         continue;   // rejected by pq_chain_options::validate
      if( fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( id ) ).fam != fc::pq::family::hash_based )
         continue;
      FC_ASSERT( current.valid() && current->disabled_pq_schemes.count( id ),
                 "Hash-based scheme ${id} can only be disabled by a hardfork or a canary proof "
                 "(BSIP PQ-B section 2)", ("id", id) );
   }
}

bool both_pq_families_disabled( const flat_set<uint8_t>& schemes )
{
   bool lattice = false;
   bool hash = false;
   for( const auto id : schemes )
   {
      if( !fc::pq::is_supported( id ) )
         continue;
      if( fc::pq::get_scheme_info( static_cast<fc::pq::scheme>( id ) ).fam == fc::pq::family::lattice )
         lattice = true;
      else
         hash = true;
   }
   return lattice && hash;
}

const char* const pq_canary_seed = "BTS-PQ1-CANARY-SEED-PLACEHOLDER";

const vector<pq_canary>& pq_canaries()
{
   static const vector<pq_canary> canaries = []() {
      using fc::pq::scheme;
      const std::vector<std::pair<scheme, const char*>> pq = {
         { scheme::ml_dsa_65,          "canary-mldsa65" },
         { scheme::ml_dsa_87,          "canary-mldsa87" },
         { scheme::slh_dsa_sha2_128s,  "canary-slhdsa128s" },
         { scheme::slh_dsa_sha2_128f,  "canary-slhdsa128f" },
         { scheme::slh_dsa_sha2_192s,  "canary-slhdsa192s" },
         { scheme::slh_dsa_shake_256s, "canary-slhdsa256s" } };
      vector<pq_canary> result;
      for( const auto& e : pq )
      {
         pq_canary c;
         c.id = static_cast<uint8_t>( e.first );
         c.account_name = e.second;
         c.key = pq_commitment_key( fc::pq::canary_public_key( e.first, pq_canary_seed ) );
         result.push_back( std::move( c ) );
      }
      pq_canary c;
      c.id = pq_canary_secp256k1;
      c.account_name = "canary-secp256k1";
      c.key = public_key_type( fc::pq::ecdsa_canary_public_key( pq_canary_seed ) );
      result.push_back( std::move( c ) );
      return result;
   }();
   return canaries;
}

namespace {
   struct value_moving_visitor
   {
      typedef bool result_type;

      template<typename Op>
      bool operator()( const Op& )const { return false; }

      bool operator()( const transfer_operation& )const { return true; }
      bool operator()( const override_transfer_operation& )const { return true; }
      bool operator()( const limit_order_create_operation& )const { return true; }
      bool operator()( const limit_order_update_operation& )const { return true; }
      bool operator()( const call_order_update_operation& )const { return true; }
      bool operator()( const bid_collateral_operation& )const { return true; }
      bool operator()( const asset_settle_operation& )const { return true; }
      bool operator()( const asset_issue_operation& )const { return true; }
      bool operator()( const asset_reserve_operation& )const { return true; }
      bool operator()( const asset_fund_fee_pool_operation& )const { return true; }
      bool operator()( const asset_claim_fees_operation& )const { return true; }
      bool operator()( const asset_claim_pool_operation& )const { return true; }
      bool operator()( const account_transfer_operation& )const { return true; }
      bool operator()( const withdraw_permission_create_operation& )const { return true; }
      bool operator()( const withdraw_permission_update_operation& )const { return true; }
      bool operator()( const withdraw_permission_claim_operation& )const { return true; }
      bool operator()( const vesting_balance_create_operation& )const { return true; }
      bool operator()( const vesting_balance_withdraw_operation& )const { return true; }
      bool operator()( const balance_claim_operation& )const { return true; }
      bool operator()( const transfer_to_blind_operation& )const { return true; }
      bool operator()( const blind_transfer_operation& )const { return true; }
      bool operator()( const transfer_from_blind_operation& )const { return true; }
      bool operator()( const htlc_create_operation& )const { return true; }
      bool operator()( const htlc_redeem_operation& )const { return true; }
      bool operator()( const ticket_create_operation& )const { return true; }
      bool operator()( const ticket_update_operation& )const { return true; }
      bool operator()( const liquidity_pool_deposit_operation& )const { return true; }
      bool operator()( const liquidity_pool_withdraw_operation& )const { return true; }
      bool operator()( const liquidity_pool_exchange_operation& )const { return true; }
      bool operator()( const samet_fund_create_operation& )const { return true; }
      bool operator()( const samet_fund_update_operation& )const { return true; }
      bool operator()( const samet_fund_borrow_operation& )const { return true; }
      bool operator()( const samet_fund_repay_operation& )const { return true; }
      bool operator()( const credit_offer_create_operation& )const { return true; }
      bool operator()( const credit_offer_update_operation& )const { return true; }
      bool operator()( const credit_offer_accept_operation& )const { return true; }
      bool operator()( const credit_deal_repay_operation& )const { return true; }
      bool operator()( const custom_authority_create_operation& )const { return true; }
      bool operator()( const custom_authority_update_operation& )const { return true; }
      bool operator()( const proposal_create_operation& op )const
      {
         for( const auto& w : op.proposed_ops )
            if( is_value_moving_operation( w.op ) )
               return true;
         return false;
      }
   };
}

void pending_change_cancel_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount should not be negative" );
}

void witness_update_pq_keys_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount should not be negative" );
   FC_ASSERT( pq_signing_keys.size() <= 2, "At most one post-quantum signing key per family" );
   bool lattice = false;
   bool hash = false;
   for( const auto& k : pq_signing_keys )
   {
      const auto s = pq_commitment_scheme( k );
      FC_ASSERT( s.valid(), "Post-quantum signing keys must be commitments of a known scheme" );
      bool& seen = fc::pq::get_scheme_info( *s ).fam == fc::pq::family::lattice ? lattice : hash;
      FC_ASSERT( !seen, "At most one post-quantum signing key per family" );
      seen = true;
   }
}

bool is_set( const pq_recovery_commitment_type& c )
{
   return c != pq_recovery_commitment_type();
}

pq_recovery_commitment_type to_recovery_commitment( const fc::pq::recovery_commitment_type& c )
{
   pq_recovery_commitment_type out;
   static_assert( pq_recovery_commitment_type::data_size() == std::tuple_size<fc::pq::recovery_commitment_type>::value,
                  "64-byte commitment" );
   std::copy( c.begin(), c.end(), reinterpret_cast<unsigned char*>( out.data() ) );
   return out;
}

void recovery_commitment_confirm_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount should not be negative" );
}

pq_recovery_commitment_type recovery_commitment_of( const fc::pq::public_key& key, const fc::sha256& salt )
{
   return to_recovery_commitment( fc::pq::recovery_commitment( key,
                                  std::vector<char>( salt.data(), salt.data() + salt.data_size() ) ) );
}

namespace {
   void validate_recovery_key( const fc::pq::public_key& key )
   {
      FC_ASSERT( key.valid() && key.get_scheme() == fc::pq::scheme::slh_dsa_shake_256s,
                 "The recovery key must be an SLH-DSA-SHAKE-256s key" );
   }
   void validate_new_authority( const authority& a, const char* what )
   {
      FC_ASSERT( a.num_auths() != 0 && a.address_auths.empty() && !a.is_impossible(),
                 "Invalid new ${w} authority", ("w", what) );
   }
}

void account_recovery_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount should not be negative" );
   FC_ASSERT( account != GRAPHENE_TEMP_ACCOUNT && account != account_id_type() );
   validate_new_authority( new_owner, "owner" );
   validate_new_authority( new_active, "active" );
   validate_recovery_key( recovery_key );
}

void account_recovery_operation::get_required_authorities( vector<authority>& a )const
{
   a.push_back( authority( 1, pq_commitment_key( recovery_key ), 1 ) );
}

void recovery_contest_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount should not be negative" );
}

void recovery_withdraw_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount should not be negative" );
   validate_recovery_key( recovery_key );
}

void validate_guardians( const pq_guardians_type& g, account_id_type account )
{
   if( !g.is_set() )
   {
      FC_ASSERT( g.threshold == 0, "Without guardians the threshold must be 0" );
      return;
   }
   FC_ASSERT( g.accounts.size() <= pq_max_guardians, "At most ${n} guardians", ("n", pq_max_guardians) );
   FC_ASSERT( g.threshold >= 1 && g.threshold <= g.accounts.size(),
              "The guardian threshold must be between 1 and the number of guardians" );
   FC_ASSERT( g.accounts.count( account ) == 0, "An account cannot be its own guardian" );
}

void dispute_resolve_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount can not be negative" );
   FC_ASSERT( guardian != account, "An account cannot be its own guardian" );
}

void pending_change_recovery_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount can not be negative" );
   validate_recovery_key( recovery_key );
}

void pending_change_recovery_operation::get_required_authorities( vector<authority>& a )const
{
   a.push_back( authority( 1, pq_commitment_key( recovery_key ), 1 ) );
}

void validate_sentinels( const flat_set<account_id_type>& sentinels, account_id_type account )
{
   FC_ASSERT( sentinels.size() <= pq_max_sentinels, "At most ${n} sentinels", ("n", pq_max_sentinels) );
   FC_ASSERT( sentinels.count( account ) == 0, "An account cannot be its own sentinel" );
}

void sentinel_cancel_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount can not be negative" );
   FC_ASSERT( sentinel != account, "An account cannot be its own sentinel" );
}

void sentinel_freeze_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount can not be negative" );
   FC_ASSERT( sentinel != account, "An account cannot be its own sentinel" );
}

void sentinel_freeze_confirm_operation::validate()const
{
   FC_ASSERT( fee.amount >= 0, "Fee amount can not be negative" );
}

void validate_vault_delay( uint32_t delay )
{
   FC_ASSERT( delay == 0 || ( delay >= pq_min_vault_delay && delay <= GRAPHENE_PQ_MAX_OWNER_CHANGE_DELAY ),
              "A vault delay must be 0 or between ${min} and ${max} seconds",
              ("min", pq_min_vault_delay)("max", GRAPHENE_PQ_MAX_OWNER_CHANGE_DELAY) );
}

void recovery_withdraw_operation::get_required_authorities( vector<authority>& a )const
{
   a.push_back( authority( 1, pq_commitment_key( recovery_key ), 1 ) );
}

bool is_value_moving_operation( const operation& op )
{
   return op.visit( value_moving_visitor() );
}

} } // graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::canary_triggered_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_cancel_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_cancel_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_executed_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::witness_update_pq_keys_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::witness_update_pq_keys_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_commitment_confirm_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_commitment_confirm_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::account_recovery_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::account_recovery_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_contest_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_contest_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_withdraw_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_withdraw_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_completed_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pq_guardians_type )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_resolve_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::dispute_resolve_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_recovery_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pending_change_recovery_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::sentinel_cancel_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::sentinel_cancel_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::sentinel_freeze_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::sentinel_freeze_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::sentinel_freeze_confirm_operation::fee_params_t )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::sentinel_freeze_confirm_operation )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pq_signature )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pq_fee_parameters )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pq_chain_options )
