/*
 * Copyright (c) 2017 Cryptonomex, Inc., and contributors.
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
#include "operation_printer.hpp"
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/htlc.hpp>
#include "wallet_api_impl.hpp"
#include <graphene/utilities/key_conversion.hpp>

namespace graphene { namespace wallet { namespace detail {

using graphene::utilities::wif_to_key;

class htlc_hash_to_string_visitor
{
public:
   typedef std::string result_type;

   result_type operator()( const fc::ripemd160& hash )const
   {
      return "RIPEMD160 " + hash.str();
   }

   result_type operator()( const fc::sha1& hash )const
   {
      return "SHA1 " + hash.str();
   }

   result_type operator()( const fc::sha256& hash )const
   {
      return "SHA256 " + hash.str();
   }
   result_type operator()( const fc::sha384& hash )const
   {
      return "SHA384 " + hash.str();
   }
   result_type operator()( const fc::sha512& hash )const
   {
      return "SHA512 " + hash.str();
   }
   result_type operator()( const fc::hash160& hash )const
   {
      return "HASH160 " + hash.str();
   }
};

std::string operation_printer::format_asset(const graphene::protocol::asset& a)const
{
   return wallet.get_asset(a.asset_id).amount_to_pretty_string(a);
}

void operation_printer::print_fee(const graphene::protocol::asset& a)const
{
   out << "   (Fee: " << format_asset(a) << ")";
}

void operation_printer::print_result()const
{
   operation_result_printer rprinter(wallet);
   std::string str_result = result.visit(rprinter);
   if( str_result != "" )
   {
      out << "   result: " << str_result;
   }
}

string operation_printer::print_memo( const fc::optional<graphene::protocol::memo_data>& memo )const
{
   std::string outstr;
   if( memo )
   {
      if( wallet.is_locked() )
      {
         out << " -- Unlock wallet to see memo.";
      } else {
         try {
            FC_ASSERT( wallet._keys.count(memo->to) > 0 || wallet._keys.count(memo->from) > 0,
                       "Memo is encrypted to a key ${to} or ${from} not in this wallet.",
                       ("to", memo->to)("from",memo->from) );
            if( wallet._keys.count(memo->to) > 0 ) {
               auto my_key = wif_to_key(wallet._keys.at(memo->to));
               FC_ASSERT(my_key, "Unable to recover private key to decrypt memo. Wallet may be corrupted.");
               outstr = memo->get_message(*my_key, static_cast<fc::ecc::public_key>(memo->from));
               out << " -- Memo: " << outstr;
            } else {
               auto my_key = wif_to_key(wallet._keys.at(memo->from));
               FC_ASSERT(my_key, "Unable to recover private key to decrypt memo. Wallet may be corrupted.");
               outstr = memo->get_message(*my_key, static_cast<fc::ecc::public_key>(memo->to));
               out << " -- Memo: " << outstr;
            }
         } catch (const fc::exception& e) {
            out << " -- could not decrypt memo";
         }
      }
   }
   return outstr;
}

void operation_printer::print_preimage(const std::vector<char>& preimage)const
{
   if (preimage.size() == 0)
      return;
   out << " with preimage \"";
   // cut it at 300 bytes max
   auto flags = out.flags();
   out << std::hex << setw(2) << setfill('0');
   for (size_t i = 0; i < std::min<size_t>(300, preimage.size()); i++)
      out << +preimage[i];
   out.flags(flags);
   if (preimage.size() > 300)
      out << "...(truncated due to size)";
   out << "\"";
}

void operation_printer::print_redeem(const graphene::protocol::htlc_id_type& id,
      const std::string& redeemer, const std::vector<char>& preimage,
      const graphene::protocol::asset& op_fee)const
{
   out << redeemer << " redeemed HTLC with id "
         << std::string( static_cast<object_id_type>(id));
   print_preimage( preimage );
   print_fee(op_fee);
}

std::string operation_printer::operator()(const transfer_from_blind_operation& op)const
{
   auto receiver = wallet.get_account( op.to );

   out <<  receiver.name
       << " received " << format_asset( op.amount ) << " from blinded balance";
   return "";
}
std::string operation_printer::operator()(const transfer_to_blind_operation& op)const
{
   auto sender = wallet.get_account( op.from );

   out <<  sender.name
       << " sent " << format_asset( op.amount ) << " to " << op.outputs.size()
       << " blinded balance" << (op.outputs.size()>1?"s":"");
   print_fee( op.fee );
   return "";
}

string operation_printer::operator()(const transfer_operation& op) const
{
   out << "Transfer " << format_asset(op.amount)
       << " from " << wallet.get_account(op.from).name << " to " << wallet.get_account(op.to).name;
   std::string memo = print_memo( op.memo );
   print_fee(op.fee);
   return memo;
}

string operation_printer::operator()(const override_transfer_operation& op) const
{
   out << wallet.get_account(op.issuer).name
       << " force-transfer " << format_asset(op.amount)
       << " from " << wallet.get_account(op.from).name << " to " << wallet.get_account(op.to).name;
   std::string memo = print_memo( op.memo );
   print_fee(op.fee);
   return memo;
}

std::string operation_printer::operator()(const account_create_operation& op) const
{
   out << "Create Account '" << op.name << "' with registrar "
       << wallet.get_account(op.registrar).name << " and referrer "
       << wallet.get_account(op.referrer).name;
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const account_update_operation& op) const
{
   out << "Update Account '" << wallet.get_account(op.account).name << "'";
   print_fee(op.fee);
   return "";
}

std::string operation_printer::operator()(const asset_create_operation& op) const
{
   out << "Create ";
   if( op.bitasset_opts.valid() )
      out << "BitAsset ";
   else
      out << "User-Issue Asset ";
   out << "'" << op.symbol << "' with issuer " << wallet.get_account(op.issuer).name;
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const asset_update_operation& op) const
{
   out << "Update asset '" << wallet.get_asset(op.asset_to_update).symbol << "'";
   print_fee(op.fee);
   return "";
}

std::string operation_printer::operator()(const asset_update_bitasset_operation& op) const
{
   out << "Update bitasset options of '" << wallet.get_asset(op.asset_to_update).symbol << "'";
   print_fee(op.fee);
   return "";
}

string operation_printer::operator()(const asset_issue_operation& op) const
{
   out << wallet.get_account(op.issuer).name
       << " issue " << format_asset(op.asset_to_issue)
       << " to " << wallet.get_account(op.issue_to_account).name;
   std::string memo = print_memo( op.memo );
   print_fee(op.fee);
   return memo;
}

string operation_printer::operator()(const asset_reserve_operation& op) const
{
   out << "Reserve (burn) " << format_asset(op.amount_to_reserve);
   print_fee(op.fee);
   return "";
}

std::string operation_printer::operator()(const asset_settle_operation& op) const
{
   out << "Force-settle " << format_asset(op.amount);
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const asset_fund_fee_pool_operation& op) const
{
   out << "Fund " << format_asset(op.amount) << " into asset fee pool of "
       << wallet.get_asset(op.asset_id).symbol;
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const asset_claim_pool_operation& op) const
{
   out << "Claim " << format_asset(op.amount_to_claim) << " from asset fee pool of "
       << wallet.get_asset(op.asset_id).symbol;
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const asset_update_feed_producers_operation& op) const
{
   out << "Update price feed producers of asset " << wallet.get_asset(op.asset_to_update).symbol
       << " to ";
   vector<string> accounts;
   accounts.reserve( op.new_feed_producers.size() );
   for( const auto& account_id : op.new_feed_producers )
   {
      accounts.push_back( wallet.get_account( account_id ).name );
   }
   out << fc::json::to_string(accounts);
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const asset_publish_feed_operation& op) const
{
   // TODO prettify the price
   out << "Publish price feed " << format_asset(op.feed.settlement_price.base)
       << " / " << format_asset(op.feed.settlement_price.quote);
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const call_order_update_operation& op) const
{
   out << "Adjust debt position with delta debt amount " << format_asset(op.delta_debt)
       << " and delta collateral amount " << format_asset(op.delta_collateral);
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const limit_order_create_operation& op) const
{
   out << "Create limit order to sell " << format_asset(op.amount_to_sell)
       << " for " << format_asset(op.min_to_receive);
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const limit_order_cancel_operation& op) const
{
   out << "Cancel limit order " << std::string( static_cast<object_id_type>(op.order) );
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const fill_order_operation& op) const
{
   out << "Pays " << format_asset(op.pays) << " for " << format_asset(op.receives)
       << " for order " << std::string( static_cast<object_id_type>(op.order_id) )
       << " as " << ( op.is_maker ? "maker" : "taker" );
   print_fee(op.fee);
   print_result();
   return "";
}

std::string operation_printer::operator()(const proposal_update_operation& op) const
{
   out << "Update proposal " << std::string( static_cast<object_id_type>(op.proposal) );
   print_fee(op.fee);
   return "";
}

std::string operation_printer::operator()(const htlc_redeem_operation& op) const
{
   print_redeem(op.htlc_id, wallet.get_account(op.redeemer).name, op.preimage, op.fee);
   return "";
}

std::string operation_printer::operator()(const htlc_redeemed_operation& op) const
{
   print_redeem(op.htlc_id, wallet.get_account(op.redeemer).name, op.preimage, op.fee);
   return "";
}

// G3-04: op 107 printer entry (parity_review_operation). Kind 0 = 6-month
// parity-pricing review, kind 1 = quarterly anonymity-set report; unknown
// kinds print raw (consensus rejects them — see parity_review_evaluator).
std::string operation_printer::operator()(const parity_review_operation& op) const
{
   auto voter = wallet.get_account( op.voter );
   out << voter.name;
   if( op.kind == graphene::protocol::GRAPHENE_STEALTH_REVIEW_SET_REPORT )
      out << " published quarterly anonymity-set report";
   else if( op.kind == graphene::protocol::GRAPHENE_STEALTH_REVIEW_PARITY )
      out << " recorded 6-month parity-pricing review";
   else
      out << " recorded parity review (unknown kind " << (unsigned)op.kind << ")";
   if( !op.note.empty() )
      out << ": " << op.note;
   print_fee(op.fee);
   return "";
}

// G2-3 stealth entries (remote-free by design: raw ids + raw blind-hidden
// counts/amounts, so offline wallets render them; see the header comment).
std::string operation_printer::operator()(const stealth_transfer_operation& op) const
{
   out << "Stealth transfer " << op.inputs.size()
       << " inputs -> " << op.outputs.size()
       << " outputs of " << std::string( static_cast<object_id_type>( op.asset_id ) )
       << " (blind amounts)"
       << "   (Fee: " << op.fee.amount.value
       << " " << std::string( static_cast<object_id_type>( op.fee.asset_id ) ) << ")";
   print_result();
   return "";
}

std::string operation_printer::operator()(const turnstile_reproof_operation& op) const
{
   out << "Turnstile reproof of " << std::string( static_cast<object_id_type>( op.asset_id ) )
       << " to V" << (unsigned)op.new_proof_version
       << "   (Fee: " << op.fee.amount.value
       << " " << std::string( static_cast<object_id_type>( op.fee.asset_id ) ) << ")";
   print_result();
   return "";
}

std::string operation_printer::operator()(const stealth_explicit_spend_operation& op) const
{
   out << "Stealth explicit spend " << op.inputs.size() << " inputs";
   if( op.outputs.empty() )
      out << " -> transparent exit " << op.amount.amount.value
          << " " << std::string( static_cast<object_id_type>( op.amount.asset_id ) )
          << " to " << std::string( static_cast<object_id_type>( op.to ) );
   else
      out << " -> " << op.outputs.size() << " blind outputs";
   out << " of " << std::string( static_cast<object_id_type>( op.asset_id ) )
       << "   (Fee: " << op.fee.amount.value
       << " " << std::string( static_cast<object_id_type>( op.fee.asset_id ) ) << ")";
   print_result();
   return "";
}

std::string operation_printer::operator()(const stealth_pool_exchange_operation& op) const
{
   out << "Stealth pool swap " << op.amount_to_sell.amount.value
       << " " << std::string( static_cast<object_id_type>( op.amount_to_sell.asset_id ) )
       << " for at least " << op.min_to_receive.amount.value
       << " " << std::string( static_cast<object_id_type>( op.min_to_receive.asset_id ) )
       << " via " << std::string( static_cast<object_id_type>( op.pool ) )
       << " (ring " << op.input.ring.size()
       << ", V" << (unsigned)op.proof_version << ")"
       << "   (Fee: " << op.fee.amount.value
       << " " << std::string( static_cast<object_id_type>( op.fee.asset_id ) ) << ")";
   print_result();
   return "";
}

std::string operation_printer::operator()(const htlc_create_operation& op) const
{
   static htlc_hash_to_string_visitor vtor;

   auto fee_asset = wallet.get_asset( op.fee.asset_id );
   auto to = wallet.get_account( op.to );
   auto from = wallet.get_account( op.from );
   operation_result_printer rprinter(wallet);
   std::string database_id = result.visit(rprinter);

   out << "Create HTLC from " << from.name << " to " << to.name
         << " with id " << database_id
         << " preimage hash: [" << op.preimage_hash.visit( vtor ) << "] ";
   print_memo( op.extensions.value.memo );
   // determine if the block that the HTLC is in is before or after LIB
   int32_t pending_blocks = hist.block_num - wallet.get_dynamic_global_properties().last_irreversible_block_num;
   if (pending_blocks > 0)
      out << " (pending " << std::to_string(pending_blocks) << " blocks)";
   print_fee(op.fee);
   return "";
}

std::string operation_printer::operator()(const graphene::protocol::unblind_to_pq_account_operation& op) const
{
   auto to = wallet.get_account( op.to );
   out << "Unblind " << format_asset( op.amount )
       << " from blinded balance to " << to.name;
   if( op.pq_memo_key )
      out << " with PQ memo key " << op.pq_memo_key->to_string();
   print_fee( op.fee );
   print_result();
   return "";
}

std::string operation_printer::operator()(const graphene::protocol::account_migrate_pq_operation& op) const
{
   auto account = wallet.get_account( op.account );
   out << "Migrate account '" << account.name << "' to PQ authority";
   if( op.owner )
      out << " (new owner authority)";
   if( op.active )
      out << " (new active authority)";
   if( op.new_memo_key )
      out << " with new PQ memo key " << op.new_memo_key->to_string();
   if( op.migrate_address_auths )
      out << " migrating " << op.address_keys.size() << " address authorities";
   print_fee( op.fee );
   print_result();
   return "";
}

std::string operation_printer::operator()(const graphene::protocol::recovery_commitment_operation& op) const
{
   auto account = wallet.get_account( op.account );
   out << "Recovery commitment for account '" << account.name << "'";
   out << " commitment: " << op.commitment.str();
   if( op.recovery_key )
      out << " recovery key: " << fc::to_base58( reinterpret_cast<const char*>( op.recovery_key->_key.data() ), op.recovery_key->_key.size() );
   out << " " << op.guardian_approvals.size() << " guardian approval(s)";
   out << " expires " << op.expiration.to_iso_string();
   print_fee( op.fee );
   print_result();
   return "";
}

std::string operation_printer::operator()(const graphene::protocol::key_transfer_operation& op) const
{
   auto from = wallet.get_account( op.from );
   out << "Transfer " << format_asset( op.amount )
       << " from " << from.name
       << " to PQ key hash " << fc::to_hex( reinterpret_cast<const char*>( op.to_key_hash.data.data() ), op.to_key_hash.data.size() );
   if( op.memo )
      out << " (PQ memo, classical fields zeroed)";
   print_fee( op.fee );
   print_result();
   return "";
}

std::string operation_printer::operator()(const graphene::protocol::key_claim_operation& op) const
{
   auto to = wallet.get_account( op.deposit_to_account );
   out << "Claim key balances into " << to.name
       << " via PQ key " << op.balance_owner_key.to_string();
   out << " (" << op.balances_to_claim.size() << " balance(s))";
   print_fee( op.fee );
   print_result();
   return "";
}

std::string operation_printer::operator()(const graphene::protocol::key_account_create_operation& op) const
{
   out << "Create key account '" << op.name << "' bound to PQ key " << op.key.to_string();
   if( op.fee_paying_account )
      out << " fee paid by " << wallet.get_account(*op.fee_paying_account).name;
   print_fee( op.fee );
   print_result();
   return "";
}

std::string operation_result_printer::operator()(const void_result& x) const
{
   return "";
}

std::string operation_result_printer::operator()(const graphene::protocol::object_id_type& oid) const
{
   return std::string(oid);
}

std::string operation_result_printer::operator()(const asset& a) const
{
   return _wallet.get_asset(a.asset_id).amount_to_pretty_string(a);
}

std::string operation_result_printer::operator()(const generic_operation_result& r) const
{
   return fc::json::to_string(r);
}

std::string operation_result_printer::operator()(const generic_exchange_operation_result& r) const
{
   // TODO show pretty amounts instead of raw json
   return fc::json::to_string(r);
}

std::string operation_result_printer::operator()(const extendable_operation_result& r) const
{
   // TODO show pretty amounts instead of raw json
   return fc::json::to_string(r);
}

}}} // graphene::wallet::detail
