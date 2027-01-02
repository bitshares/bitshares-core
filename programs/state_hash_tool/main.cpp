/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * bts-state-hash — Phase 0 standalone state digest tool (§10 Phase 0).
 *
 * Reproduces the CSE-1 + MuHash state digest. Off-chain only; no consensus
 * change. The primary conformance test is that rolling-mode and sweep-mode
 * accumulation produce identical output (§3.2).
 */

#include <graphene/chain/cse_encoding.hpp>
#include <graphene/chain/cse_exclusion_registry.hpp>
#include <graphene/chain/muhash_commitment.hpp>

#include <iostream>
#include <string>
#include <vector>
#include <cstdio>

using namespace graphene::chain::cse;

namespace {

/// A synthetic account-like object: (space, type, instance, canonical body).
using sample_object = std::tuple<uint8_t, uint8_t, uint64_t, std::vector<char>>;

/// Encode a synthetic account-like object: tag 1 = name (string), tag 2 =
/// balance (int64). Returns canonical body bytes.
std::vector<char> encode_sample_account(const std::string& name, int64_t balance) {
    cse_encoder e;
    e.write_tag(1);
    e.write_u32(static_cast<uint32_t>(name.size()));
    e.write_bytes(name.data(), name.size());
    e.write_tag(2);
    e.write_i64(balance);
    return e.buffer();
}

fc::sha256 leaf_of(const sample_object& o) {
    return compute_leaf(std::get<0>(o), std::get<1>(o), std::get<2>(o), std::get<3>(o));
}

/// Sweep digest: recompute the accumulator from scratch over a final set.
fc::sha256 sweep_digest(const std::vector<sample_object>& objects) {
    muhash_commitment m;
    for (const auto& o : objects) {
        m.insert(leaf_of(o));
    }
    return m.finalize();
}

std::string sha_hex(const fc::sha256& s) {
    std::string out;
    out.reserve(64);
    for (size_t i = 0; i < s.data_size(); ++i) {
        char buf[3];
        snprintf(buf, sizeof(buf), "%02x", (unsigned char)s.data()[i]);
        out += buf;
    }
    return out;
}

} // anonymous namespace

int main(int argc, char** argv) {
    bool self_test = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--self-test") self_test = true;
    }

    if (self_test) {
        // Final live set: three accounts at distinct IDs.
        const sample_object alice(1, 2, 1001, encode_sample_account("alice", 1000));
        const sample_object bob  (1, 2, 1002, encode_sample_account("bob",   2000));
        const sample_object carol(1, 2, 1003, encode_sample_account("carol", 3000));

        // Rolling path: follow a mutation sequence that ends at the same
        // live set, so the digest must match a recompute. Unlike folding
        // the same set twice, this exercises modify() and remove().
        muhash_commitment rolling;
        rolling.insert(leaf_of(alice));
        rolling.insert(leaf_of(bob));
        rolling.insert(leaf_of(carol));

        // modify alice 1000 -> 1500 -> 1000
        const sample_object alice_rich(1, 2, 1001, encode_sample_account("alice", 1500));
        rolling.modify(leaf_of(alice), leaf_of(alice_rich));
        rolling.modify(leaf_of(alice_rich), leaf_of(alice));

        // remove bob, then re-create him unchanged
        rolling.remove(leaf_of(bob));
        rolling.insert(leaf_of(bob));

        fc::sha256 roll = rolling.finalize();
        fc::sha256 sweep = sweep_digest({alice, bob, carol});

        std::cout << "bts-state-hash Phase 0 self-test\n";
        std::cout << "rolling digest: " << sha_hex(roll) << "\n";
        std::cout << "sweep   digest: " << sha_hex(sweep) << "\n";

        if (roll == sweep) {
            std::cout << "PASS: rolling == sweep (primary conformance test §3.2)\n";
            return 0;
        } else {
            std::cerr << "FAIL: rolling != sweep\n";
            return 1;
        }
    }

    std::cerr << "Usage: state_hash_tool --self-test\n";
    return 2;
}
