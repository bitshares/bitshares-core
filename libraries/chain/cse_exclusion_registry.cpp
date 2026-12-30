/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 Exclusion Registry implementation (§2.3 rule 8).
 */

#include <graphene/chain/cse_exclusion_registry.hpp>

#include <algorithm>

namespace graphene { namespace chain { namespace cse {

namespace {

/// Pack space/type/instance into a u64 key. instance == 0 is the wildcard.
uint64_t pack_key(uint8_t space, uint8_t type, uint64_t instance) {
    return ((uint64_t)space << 56) | ((uint64_t)type << 48) | instance;
}

} // anonymous namespace

exclusion_registry::exclusion_registry() : _version(current_version) {

    // --- Whole-type exclusions (§2.1 "Excluded") ---
    // These types are not part of the CSE-1 include set at all. instance == 0
    // marks a wildcard over all instances; the field name is empty to signal
    // "exclude the entire type". Encoder must treat empty field as type-level
    // exclusion.

    // 1.0 null, 1.1 base, 1.9 custom, 1.11 operation_history (protocol space)
    _by_type[pack_key(1, 0, 0)].push_back("");      // null
    _by_type[pack_key(1, 1, 0)].push_back("");      // base
    _by_type[pack_key(1, 9, 0)].push_back("");      // custom (unused)
    _by_type[pack_key(1, 11, 0)].push_back("");     // operation_history

    // 2.2 reserved0, 2.7 transaction_history, 2.9 account_history (impl space)
    _by_type[pack_key(2, 2, 0)].push_back("");      // reserved0
    _by_type[pack_key(2, 7, 0)].push_back("");      // transaction_history
    _by_type[pack_key(2, 9, 0)].push_back("");      // account_history

    // --- Per-field exclusions for include-set types ---
    // Fields that are derivable, operator-local, or non-consensus. These must
    // be kept in sync with the C++ struct definitions and the BSIP spec.
    // Entries are added below as struct definitions are audited.

    // 1.15 balance: no non-consensus fields in base struct (all fields are
    // consensus state: owner, asset_type, balance).

    // 1.8 call_order: no non-consensus fields (collateral, debt, etc. are
    // consensus state).

    // 1.12 withdraw_permission: period_start_time and claimed_this_period are
    // cached values updated only after withdrawal operations.
    _by_type[pack_key(1, 12, 0)].push_back("period_start_time");
    _by_type[pack_key(1, 12, 0)].push_back("claimed_this_period");

    // 1.10 proposal: fail_reason is set during processing, not consensus state.
    _by_type[pack_key(1, 10, 0)].push_back("fail_reason");

    // 1.22 credit_deal: offer_owner and debt_asset are redundant, derivable
    // from offer_id.
    _by_type[pack_key(1, 22, 0)].push_back("offer_owner");
    _by_type[pack_key(1, 22, 0)].push_back("debt_asset");

    // 2.6 account_statistics: many fields are cached, maintenance-maintained,
    // or GUI-tracking values.
    _by_type[pack_key(2, 6, 0)].push_back("name");
    _by_type[pack_key(2, 6, 0)].push_back("total_core_in_orders");
    _by_type[pack_key(2, 6, 0)].push_back("core_in_balance");
    _by_type[pack_key(2, 6, 0)].push_back("has_cashback_vb");
    _by_type[pack_key(2, 6, 0)].push_back("is_voting");
    _by_type[pack_key(2, 6, 0)].push_back("vp_all");
    _by_type[pack_key(2, 6, 0)].push_back("vp_active");
    _by_type[pack_key(2, 6, 0)].push_back("vp_committee");
    _by_type[pack_key(2, 6, 0)].push_back("vp_witness");
    _by_type[pack_key(2, 6, 0)].push_back("vp_worker");
    _by_type[pack_key(2, 6, 0)].push_back("vote_tally_time");
    _by_type[pack_key(2, 6, 0)].push_back("pending_fees");
    _by_type[pack_key(2, 6, 0)].push_back("pending_vested_fees");

    // 2.4 asset_bitasset_data: median/current feeds and derived values are
    // recomputed during maintenance.
    _by_type[pack_key(2, 4, 0)].push_back("median_feed");
    _by_type[pack_key(2, 4, 0)].push_back("current_feed");
    _by_type[pack_key(2, 4, 0)].push_back("current_feed_publication_time");
    _by_type[pack_key(2, 4, 0)].push_back("current_maintenance_collateralization");
    _by_type[pack_key(2, 4, 0)].push_back("current_initial_collateralization");
    _by_type[pack_key(2, 4, 0)].push_back("force_settled_volume");
    _by_type[pack_key(2, 4, 0)].push_back("asset_cer_updated");
    _by_type[pack_key(2, 4, 0)].push_back("feed_cer_updated");

    // 2.12 witness_schedule: current_shuffled_witnesses is recomputed at
    // maintenance boundaries.
    _by_type[pack_key(2, 12, 0)].push_back("current_shuffled_witnesses");

    // 2.13 budget_record: all fields are interval-derived.
    _by_type[pack_key(2, 13, 0)].push_back("time_since_last_budget");
    _by_type[pack_key(2, 13, 0)].push_back("from_initial_reserve");
    _by_type[pack_key(2, 13, 0)].push_back("from_accumulated_fees");
    _by_type[pack_key(2, 13, 0)].push_back("from_unused_witness_budget");
    _by_type[pack_key(2, 13, 0)].push_back("requested_witness_budget");
    _by_type[pack_key(2, 13, 0)].push_back("total_budget");
    _by_type[pack_key(2, 13, 0)].push_back("witness_budget");
    _by_type[pack_key(2, 13, 0)].push_back("worker_budget");
    _by_type[pack_key(2, 13, 0)].push_back("leftover_worker_funds");
    _by_type[pack_key(2, 13, 0)].push_back("supply_delta");

    // 1.2 account: whitelisted/blacklisted accounts are GUI tracking.
    _by_type[pack_key(1, 2, 0)].push_back("whitelisted_accounts");
    _by_type[pack_key(1, 2, 0)].push_back("blacklisted_accounts");

    // 1.6 witness: url is a UI field.
    _by_type[pack_key(1, 6, 0)].push_back("url");

    // 1.5 committee_member: url is a UI field.
    _by_type[pack_key(1, 5, 0)].push_back("url");

    // 1.14 worker: name and url are UI fields.
    _by_type[pack_key(1, 14, 0)].push_back("name");
    _by_type[pack_key(1, 14, 0)].push_back("url");

    // NOTE: The full per-field list must be completed by auditing each
    // include-set object struct (see BSIP §2.1 include set). A field marked
    // here but not present in a struct is harmlessly ignored. A consensus
    // field accidentally omitted from this list IS included in the digest,
    // which is the safe direction (digest stays stable); a non-consensus
    // field NOT listed here WOULD be included and breaks cross-node agreement.
}

bool exclusion_registry::is_excluded(uint8_t space, uint8_t type,
                                     uint64_t instance,
                                     const std::string& field) const {
    // Type-level exclusion: empty field name means exclude the whole type.
    auto it = _by_type.find(pack_key(space, type, instance));
    if (it != _by_type.end()) {
        for (const auto& f : it->second) {
            if (f.empty()) return true;   // whole type excluded
            if (f == field) return true;  // specific field excluded
        }
    }
    // Wildcard over all instances of the type (instance == 0 key matches any
    // instance because we store instance==0 as the wildcard key).
    auto wit = _by_type.find(pack_key(space, type, 0));
    if (wit != _by_type.end() && instance != 0) {
        for (const auto& f : wit->second) {
            if (f.empty()) return true;
            if (f == field) return true;
        }
    }
    return false;
}

}}} // namespace graphene::chain::cse
