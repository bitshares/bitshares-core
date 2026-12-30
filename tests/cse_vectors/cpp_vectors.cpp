/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 test vectors (§2) and MuHash conformance tests (§3).
 *
 * Verifies:
 *  * leaf encoding is deterministic across builds
 *  * rolling-mode and sweep-mode accumulation produce identical output
 *  * insert/remove/modify are consistent (insert then remove = identity)
 *  * exclusion registry drops non-consensus fields
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/cse_encoding.hpp>
#include <graphene/chain/cse_exclusion_registry.hpp>
#include <graphene/chain/muhash_commitment.hpp>
#include <graphene/chain/cse_field_table.hpp>
#include <graphene/chain/cse_protocol_encoders.hpp>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace graphene::chain::cse;

namespace {

std::string sha_hex(const fc::sha256& s) {
    std::string out;
    out.reserve(64);
    for (size_t i = 0; i < s.data_size(); ++i) {
        char b[4];
        snprintf(b, sizeof(b), "%02x", (unsigned char)s.data()[i]);
        out += b;
    }
    return out;
}

/// Canonical body for a synthetic account: tag 1 = name, tag 2 = balance.
std::vector<char> account_body(const std::string& name, int64_t balance) {
    cse_encoder e;
    e.write_tag(1);
    e.write_u32(static_cast<uint32_t>(name.size()));
    e.write_bytes(name.data(), name.size());
    e.write_tag(2);
    e.write_i64(balance);
    return e.buffer();
}

int failures = 0;

void check(bool cond, const std::string& msg) {
    if (cond) {
        std::printf("PASS: %s\n", msg.c_str());
    } else {
        std::printf("FAIL: %s\n", msg.c_str());
        ++failures;
    }
}

} // anonymous namespace

int main() {
    // --- exclusion registry ---
    exclusion_registry reg;
    check(reg.version() == exclusion_registry::current_version,
          "exclusion registry reports current version");

    // Excluded whole types (null, base, custom, operation_history, reserved0,
    // transaction_history, account_history) are excluded at type level.
    check(reg.is_excluded(1, 0, 0, ""), "null type excluded (type level)");
    check(reg.is_excluded(1, 1, 0, ""), "base type excluded (type level)");
    check(reg.is_excluded(1, 9, 0, ""), "custom type excluded (type level)");
    check(reg.is_excluded(1, 11, 0, ""),
          "operation_history type excluded (type level)");
    check(reg.is_excluded(2, 2, 0, ""), "reserved0 type excluded (type level)");
    check(reg.is_excluded(2, 7, 0, ""),
          "transaction_history type excluded (type level)");
    check(reg.is_excluded(2, 9, 0, ""),
          "account_history type excluded (type level)");

    // Include-set types are NOT excluded at type level.
    check(!reg.is_excluded(1, 2, 1001, ""), "account type not excluded");
    check(!reg.is_excluded(1, 3, 2001, ""), "asset type not excluded");
    check(!reg.is_excluded(2, 0, 3001, ""),
          "global_property type not excluded");

    // --- leaf determinism ---
    auto body1 = account_body("alice", 1000);
    auto leaf1 = compute_leaf(1, 2, 1001, body1);
    auto leaf1b = compute_leaf(1, 2, 1001, body1);
    check(leaf1 == leaf1b, "leaf encoding is deterministic");

    // Different instance -> different leaf.
    auto leaf2 = compute_leaf(1, 2, 1002, body1);
    check(leaf1 != leaf2, "different instance produces different leaf");

    // Different space -> different leaf.
    auto leaf3 = compute_leaf(2, 0, 1001, body1);
    check(leaf1 != leaf3, "different space produces different leaf");

    // --- rolling vs sweep (primary conformance test §3.2) ---
    // Rolling mode follows mutations (create / modify / remove); sweep mode
    // recomputes from the final object set. They must agree.
    struct live_obj {
        uint8_t space; uint8_t type; uint64_t instance; std::vector<char> body;
    };
    auto leaf_of = [](const live_obj& o) {
        return compute_leaf(o.space, o.type, o.instance, o.body);
    };

    std::vector<live_obj> live;
    muhash_commitment rolling;

    // create 1.2.1001
    live.push_back({1, 2, 1001, account_body("alice", 1000)});
    rolling.insert(leaf_of(live.back()));
    // create 1.2.1002
    live.push_back({1, 2, 1002, account_body("bob", 2000)});
    rolling.insert(leaf_of(live.back()));
    // modify 1.2.1001
    {
        fc::sha256 old_leaf = leaf_of(live[0]);
        live[0].body = account_body("alice", 1500);
        rolling.modify(old_leaf, leaf_of(live[0]));
    }
    // create then remove 1.3.3001
    live.push_back({1, 3, 3001, account_body("asset-A", 5000000)});
    rolling.insert(leaf_of(live.back()));
    {
        fc::sha256 removed = leaf_of(live.back());
        live.pop_back();
        rolling.remove(removed);
    }
    // create 1.2.1003
    live.push_back({1, 2, 1003, account_body("carol", 3000)});
    rolling.insert(leaf_of(live.back()));

    muhash_commitment sweep;
    for (const auto& o : live) sweep.insert(leaf_of(o));
    check(rolling.finalize() == sweep.finalize(),
          "rolling (create/modify/remove) == sweep digest (primary conformance test)");

    // --- insert/remove/modify consistency ---
    muhash_commitment m;
    m.insert(leaf1);
    auto after_insert = m.finalize();
    m.remove(leaf1);
    auto after_remove = m.finalize();
    // After insert then remove, accumulator should equal empty-set digest.
    muhash_commitment empty;
    auto empty_digest = empty.finalize();
    check(after_remove == empty_digest,
          "insert then remove returns to empty-set digest");

    // modify(old, new) == remove(old) then insert(new).
    muhash_commitment m1, m2;
    m1.modify(leaf1, leaf2);
    m2.remove(leaf1);
    m2.insert(leaf2);
    check(m1.finalize() == m2.finalize(),
          "modify equals remove+insert");

    // --- object_id leaf wrapper ---
    fc::sha256 leaf_via_id = cse_encoder::hash_leaf(1, 2, 1001, body1);
    check(leaf_via_id == leaf1, "hash_leaf matches compute_leaf");

    // --- encoder writes little-endian ---
    cse_encoder e;
    e.write_u32(0x01020304);
    std::vector<char> expected_le = {0x04, 0x03, 0x02, 0x01};
    check(e.buffer() == expected_le, "write_u32 is little-endian");

    e.write_u64(0x1122334455667788ULL);
    std::vector<char> expected_le64 = {static_cast<char>(0x88),
                                       static_cast<char>(0x77),
                                       static_cast<char>(0x66),
                                       static_cast<char>(0x55),
                                       static_cast<char>(0x44),
                                       static_cast<char>(0x33),
                                       static_cast<char>(0x22),
                                       static_cast<char>(0x11)};
    // buffer currently holds the u32; check last 8 bytes.
    std::vector<char> last8(e.buffer().end() - 8, e.buffer().end());
    check(last8 == expected_le64, "write_u64 is little-endian");

    // --- share_type as int64 ---
    cse_encoder e2;
    e2.write_i64(-1);
    std::vector<char> neg_one = {static_cast<char>(0xff),
                                 static_cast<char>(0xff),
                                 static_cast<char>(0xff),
                                 static_cast<char>(0xff),
                                 static_cast<char>(0xff),
                                 static_cast<char>(0xff),
                                 static_cast<char>(0xff),
                                 static_cast<char>(0xff)};
    check(e2.buffer() == neg_one, "write_i64(-1) is 0xff x8 (two's complement)");

    // --- exclusion registry completeness spot checks ---
    check(reg.is_excluded(1, 12, 0, "period_start_time"),
          "withdraw_permission.period_start_time excluded");
    check(reg.is_excluded(1, 12, 0, "claimed_this_period"),
          "withdraw_permission.claimed_this_period excluded");
    check(reg.is_excluded(1, 10, 0, "fail_reason"),
          "proposal.fail_reason excluded");
    check(reg.is_excluded(1, 22, 0, "offer_owner"),
          "credit_deal.offer_owner excluded");
    check(reg.is_excluded(2, 6, 0, "vp_all"),
          "account_statistics.vp_all excluded");
    check(reg.is_excluded(2, 4, 0, "median_feed"),
          "asset_bitasset_data.median_feed excluded");
    check(reg.is_excluded(2, 13, 0, "total_budget"),
          "budget_record.total_budget excluded");
    check(!reg.is_excluded(1, 2, 0, "name"),
          "account.name not excluded");
    check(!reg.is_excluded(1, 3, 0, "symbol"),
          "asset.symbol not excluded");

    // --- CSE encoder registration ---
    using namespace graphene::chain::cse;
    cse_object_codec codec;
    register_protocol_encoders(codec);
    register_implementation_encoders(codec);
    check(codec.registry_complete(),
          "all CSE include-set encoders registered");
    check(codec.missing_types().empty(),
          "no missing CSE encoder types");

    if (failures == 0) {
        std::printf("\nAll CSE-1 / MuHash tests passed.\n");
        return 0;
    }
    std::printf("\n%d test(s) FAILED.\n", failures);
    return 1;
}
