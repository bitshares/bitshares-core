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
#pragma once
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/account.hpp>
#include <graphene/protocol/assert.hpp>
#include <graphene/protocol/asset_ops.hpp>
#include <graphene/protocol/balance.hpp>
#include <graphene/protocol/committee_member.hpp>
#include <graphene/protocol/confidential.hpp>
#include <graphene/protocol/credit_offer.hpp>
#include <graphene/protocol/oracle.hpp>
#include <graphene/protocol/accs_ops.hpp>
#include <graphene/protocol/custom.hpp>
#include <graphene/protocol/custom_authority.hpp>
#include <graphene/protocol/fba.hpp>
#include <graphene/protocol/htlc.hpp>
#include <graphene/protocol/liquidity_pool.hpp>
#include <graphene/protocol/market.hpp>
#include <graphene/protocol/proposal.hpp>
#include <graphene/protocol/samet_fund.hpp>
#include <graphene/protocol/stealth.hpp>
#include <graphene/protocol/ticket.hpp>
#include <graphene/protocol/transfer.hpp>
#include <graphene/protocol/vault_ops.hpp>
#include <graphene/protocol/challenge_ops.hpp>
#include <graphene/protocol/vault_lifecycle_ops.hpp>
#include <graphene/protocol/h2_economics.hpp>
#include <graphene/protocol/issuance_ops.hpp>
#include <graphene/protocol/seasoning_ops.hpp>
#include <graphene/protocol/vesting.hpp>
#include <graphene/protocol/withdraw_permission.hpp>
#include <graphene/protocol/witness.hpp>
#include <graphene/protocol/worker.hpp>
#include <graphene/protocol/key_transfer.hpp>
#include <graphene/protocol/key_sidechain.hpp>
#include <graphene/protocol/anchor_ops.hpp>

namespace graphene { namespace protocol {

   /**
    * @ingroup operations
    *
    * Defines the set of valid operations as a discriminated union type.
    */
   using operation = fc::static_variant<
            /*  0 */ transfer_operation,
            /*  1 */ limit_order_create_operation,
            /*  2 */ limit_order_cancel_operation,
            /*  3 */ call_order_update_operation,
            /*  4 */ fill_order_operation,           // VIRTUAL
            /*  5 */ account_create_operation,
            /*  6 */ account_update_operation,
            /*  7 */ account_whitelist_operation,
            /*  8 */ account_upgrade_operation,
            /*  9 */ account_transfer_operation,
            /* 10 */ asset_create_operation,
            /* 11 */ asset_update_operation,
            /* 12 */ asset_update_bitasset_operation,
            /* 13 */ asset_update_feed_producers_operation,
            /* 14 */ asset_issue_operation,
            /* 15 */ asset_reserve_operation,
            /* 16 */ asset_fund_fee_pool_operation,
            /* 17 */ asset_settle_operation,
            /* 18 */ asset_global_settle_operation,
            /* 19 */ asset_publish_feed_operation,
            /* 20 */ witness_create_operation,
            /* 21 */ witness_update_operation,
            /* 22 */ proposal_create_operation,
            /* 23 */ proposal_update_operation,
            /* 24 */ proposal_delete_operation,
            /* 25 */ withdraw_permission_create_operation,
            /* 26 */ withdraw_permission_update_operation,
            /* 27 */ withdraw_permission_claim_operation,
            /* 28 */ withdraw_permission_delete_operation,
            /* 29 */ committee_member_create_operation,
            /* 30 */ committee_member_update_operation,
            /* 31 */ committee_member_update_global_parameters_operation,
            /* 32 */ vesting_balance_create_operation,
            /* 33 */ vesting_balance_withdraw_operation,
            /* 34 */ worker_create_operation,
            /* 35 */ custom_operation,
            /* 36 */ assert_operation,
            /* 37 */ balance_claim_operation,
            /* 38 */ override_transfer_operation,
            /* 39 */ transfer_to_blind_operation,
            /* 40 */ blind_transfer_operation,
            /* 41 */ transfer_from_blind_operation,
            /* 42 */ asset_settle_cancel_operation,  // VIRTUAL
            /* 43 */ asset_claim_fees_operation,
            /* 44 */ fba_distribute_operation,       // VIRTUAL
            /* 45 */ bid_collateral_operation,
            /* 46 */ execute_bid_operation,          // VIRTUAL
            /* 47 */ asset_claim_pool_operation,
            /* 48 */ asset_update_issuer_operation,
            /* 49 */ htlc_create_operation,
            /* 50 */ htlc_redeem_operation,
            /* 51 */ htlc_redeemed_operation,         // VIRTUAL
            /* 52 */ htlc_extend_operation,
            /* 53 */ htlc_refund_operation,           // VIRTUAL
            /* 54 */ custom_authority_create_operation,
            /* 55 */ custom_authority_update_operation,
            /* 56 */ custom_authority_delete_operation,
            /* 57 */ ticket_create_operation,
            /* 58 */ ticket_update_operation,
            /* 59 */ liquidity_pool_create_operation,
            /* 60 */ liquidity_pool_delete_operation,
            /* 61 */ liquidity_pool_deposit_operation,
            /* 62 */ liquidity_pool_withdraw_operation,
            /* 63 */ liquidity_pool_exchange_operation,
            /* 64 */ samet_fund_create_operation,
            /* 65 */ samet_fund_delete_operation,
            /* 66 */ samet_fund_update_operation,
            /* 67 */ samet_fund_borrow_operation,
            /* 68 */ samet_fund_repay_operation,
            /* 69 */ credit_offer_create_operation,
            /* 70 */ credit_offer_delete_operation,
            /* 71 */ credit_offer_update_operation,
            /* 72 */ credit_offer_accept_operation,
            /* 73 */ credit_deal_repay_operation,
            /* 74 */ credit_deal_expired_operation,   // VIRTUAL
            /* 75 */ liquidity_pool_update_operation,
            /* 76 */ credit_deal_update_operation,
            /* 77 */ limit_order_update_operation,
            /* 78 */ unblind_to_pq_account_operation,
            /* 79 */ account_migrate_pq_operation,
            /* 80 */ recovery_commitment_operation,
            /* 81 */ key_transfer_operation,          // BTS-KA-1: transfer to PQ key hash
            /* 82 */ key_claim_operation,             // BTS-KA-1: claim key balances
            /* 83 */ key_account_create_operation,    // BTS-KA-1: purchase name attribute
            /* 84 */ attest_anchor_operation,
            /* 85 */ dispute_anchor_operation,        // PWND: anchor attestation / dispute
            /* 86 */ oracle_create_operation,         // Track-B (stealth 78, +8), fail-closed
            /* 87 */ oracle_update_operation,         // Track-B (stealth 79, +8), fail-closed
            /* 88 */ oracle_delete_operation,         // Track-B (stealth 80, +8), fail-closed
            /* 89 */ oracle_publish_operation,        // Track-B (stealth 81, +8), fail-closed
            /* 90 */ reference_asset_create_operation, // Track-B (stealth 82, +8), fail-closed
            /* 91 */ vault_register_operation,         // Track-B (stealth 83, +8), fail-closed
            /* 92 */ vault_bond_lock_operation,        // Track-B (stealth 84, +8), fail-closed
            /* 93 */ oracle_bond_lock_operation,       // Track-B (stealth 85, +8), fail-closed
            /* 94 */ oracle_bond_release_operation,    // Track-B (stealth 86, +8), fail-closed
            /* 95 */ vault_challenge_operation,        // Track-B (stealth 87, +8), fail-closed
            /* 96 */ oracle_dispute_operation,         // Track-B (stealth 88, +8), fail-closed
            /* 97 */ oracle_dispute_escalate_operation, // Track-B (stealth 89, +8), fail-closed
            /* 98 */ challenge_vote_operation,         // Track-B (stealth 90, +8), fail-closed
            /* 99 */ vault_rotate_operation,           // Track-B (stealth 91, +8), fail-closed
            /* 100 */ vault_bond_release_operation,    // Track-B (stealth 92, +8), fail-closed
            /* 101 */ vault_resolve_operation,         // Track-B (stealth 93, +8), fail-closed
            /* 102 */ pair_freeze_operation,           // Track-B (stealth 94, +8), fail-closed
            /* 103 */ winddown_claim_operation,        // Track-B (stealth 95, +8), fail-closed
            /* 104 */ oracle_fallback_set_operation,   // Track-B (stealth 96, +8), fail-closed
            /* 105 */ oracle_unfreeze_operation,       // Track-B (stealth 97, +8), fail-closed
            /* 106 */ seasoning_verify_operation,      // Track-B (stealth 98, +8), fail-closed
            /* 107 */ hybrid_mint_operation,           // Track-B (stealth 99, +8), fail-closed
            /* 108 */ hybrid_redeem_operation,         // Track-B (stealth 100, +8), fail-closed
            /* 109 */ offset_deposit_operation,        // Track-B (stealth 101, +8), fail-closed
            /* 110 */ offset_claim_operation,          // Track-B (stealth 102, +8), fail-closed
            /* 111 */ issuance_exit_request_operation, // Track-B (stealth 103, +8), fail-closed
            /* 112 */ stealth_transfer_operation,      // Stealth active (stealth 104, +8), BSIP-2, hardfork-gated
            /* 113 */ freeze_blind_operation,          // Stealth active (stealth 105, +8), BSIP-2, hardfork-gated
            /* 114 */ turnstile_reproof_operation,     // Stealth active (stealth 106, +8), BSIP-2, hardfork-gated
            /* 115 */ parity_review_operation,         // Stealth active (stealth 107, +8), BSIP-2 §2, hardfork-gated
            /* 116 */ stealth_explicit_spend_operation, // Stealth active (stealth 108, +8), hardfork-gated
            /* 117 */ stealth_pool_exchange_operation, // RESERVED: swap, fail-closed, no evaluator (stealth 109, +8)
            /* 118 */ oracle_foreign_publish_operation, // Track-B (stealth 110, +8), fail-closed
            /* 119 */ accs_declare_gateway_operation,   // Track-B (stealth 111, +8), fail-closed
            /* 120 */ accs_deactivate_gateway_operation, // Track-B (stealth 112, +8), fail-closed
            /* 121 */ accs_create_offer_operation,      // Track-B (stealth 113, +8), fail-closed
            /* 122 */ accs_cancel_offer_operation,      // Track-B (stealth 114, +8), fail-closed
            /* 123 */ accs_match_offer_operation,       // Track-B (stealth 115, +8), fail-closed
            /* 124 */ accs_fulfill_operation,           // Track-B (stealth 116, +8), fail-closed
            /* 125 */ accs_claim_griefing_operation,      // Track-B (stealth 117, +8), fail-closed
            /* 126 */ key_to_key_transfer_operation,      // PQ key → PQ key (BSIP-158)
            /* 127 */ key_to_blind_transfer_operation,    // PQ key → stealth blind (BSIP-158)
            /* 128 */ blind_to_key_transfer_operation,    // stealth blind → PQ key (BSIP-158)
            /* 129 */ key_to_account_transfer_operation   // PQ key → named account (BSIP-158)
         >;

   /**
    *  Appends required authorites to the result vector.  The authorities appended are not the
    *  same as those returned by get_required_auth 
    *
    *  @return a set of required authorities for @p op
    */
   void operation_get_required_authorities( const operation& op,
                                            flat_set<account_id_type>& active,
                                            flat_set<account_id_type>& owner,
                                            vector<authority>& other,
                                            bool ignore_custom_operation_required_auths );

   void operation_validate( const operation& op );

   /**
    *  @brief necessary to support nested operations inside the proposal_create_operation
    */
   struct op_wrapper
   {
         explicit op_wrapper(const operation& op = operation()):op(op){}
         operation op;
   };

} } // graphene::protocol

FC_REFLECT_TYPENAME( graphene::protocol::operation )
FC_REFLECT( graphene::protocol::op_wrapper, (op) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::op_wrapper )
