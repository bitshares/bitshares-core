/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * STARK backend tests (Phase 5, §10).
 *
 * Verifies:
 *  * Valid interval proof generates and verifies (anchors_match = true)
 *  * Wrong anchor: proof generated with anchor A fails verification
 *      when verifier expects anchor B (anchors_match = false)
 *  * Tampered proof: modifying proof bytes causes verification failure
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/stark_backend.hpp>
#include <graphene/chain/interval_proof.hpp>

#include <cstdio>
#include <cstring>
#include <vector>

using namespace graphene::chain::cse;

namespace {

int failures = 0;

void check(bool cond, const char* msg) {
   if (cond) {
      std::printf("PASS: %s\n", msg);
   } else {
      std::printf("FAIL: %s\n", msg);
      ++failures;
   }
}

fc::sha256 make_hash(uint8_t byte) {
   fc::sha256 h;
   std::memset(h.data(), byte, 32);
   return h;
}

} // anonymous namespace

int main() {
   // --- Valid interval proof generates and verifies ---
   {
      std::vector<fc::sha256> transitions;
      for (int i = 0; i < 5; ++i)
         transitions.push_back(make_hash(static_cast<uint8_t>(i + 1)));

      fc::sha256 start_anchor = make_hash(0xAA);
      fc::sha256 end_anchor = make_hash(0xBB);

      stark_proof proof;
      auto result = generate_interval_proof_stark(
         transitions, 100, 104, start_anchor, end_anchor, proof);

      check(result.valid, "generate: valid interval proof is valid");
      check(result.anchors_match, "generate: anchors_match is true");
      check(result.error_message.empty(), "generate: no error message");
      check(!proof.serialized.empty(), "generate: proof serialized non-empty");

      // Verify
      interval_validity_proof ivp;
      ivp.start_height = 100;
      ivp.end_height = 104;
      ivp.start_anchor_hash = start_anchor;
      ivp.end_anchor_hash = end_anchor;
      ivp.stark_proof.assign(proof.serialized.begin(), proof.serialized.end());
      ivp.proving_system = proof.proving_system;

      auto vresult = verify_interval_proof(ivp);
      check(vresult.valid, "verify: valid interval proof verifies");
      check(vresult.anchors_match, "verify: anchors_match is true");
      check(vresult.error_message.empty(), "verify: no error message");
   }

   // --- Wrong anchor: proof generated with anchor A fails when
   //     verifier expects anchor B ---
   {
      std::vector<fc::sha256> transitions;
      for (int i = 0; i < 3; ++i)
         transitions.push_back(make_hash(static_cast<uint8_t>(i + 1)));

      fc::sha256 start_anchor_a = make_hash(0xAA);
      fc::sha256 end_anchor_a = make_hash(0xBB);
      fc::sha256 start_anchor_b = make_hash(0xCC);
      fc::sha256 end_anchor_b = make_hash(0xDD);

      stark_proof proof;
      auto result = generate_interval_proof_stark(
         transitions, 100, 102, start_anchor_a, end_anchor_a, proof);
      check(result.valid, "wrong anchor: proof generates with anchor A");

      // Verify with mismatched anchor B
      interval_validity_proof ivp;
      ivp.start_height = 100;
      ivp.end_height = 102;
      ivp.start_anchor_hash = start_anchor_b; // mismatch!
      ivp.end_anchor_hash = end_anchor_b;     // mismatch!
      ivp.stark_proof.assign(proof.serialized.begin(), proof.serialized.end());
      ivp.proving_system = proof.proving_system;

      auto vresult = verify_interval_proof(ivp);
      check(!vresult.valid || !vresult.anchors_match,
            "wrong anchor: verification rejects mismatched anchors");
   }

   // --- Tampered proof: modifying proof bytes causes failure ---
   {
      std::vector<fc::sha256> transitions;
      for (int i = 0; i < 3; ++i)
         transitions.push_back(make_hash(static_cast<uint8_t>(i + 1)));

      fc::sha256 start_anchor = make_hash(0xAA);
      fc::sha256 end_anchor = make_hash(0xBB);

      stark_proof proof;
      auto result = generate_interval_proof_stark(
         transitions, 100, 102, start_anchor, end_anchor, proof);
      check(result.valid, "tamper: proof generates");

      // Tamper: flip a byte in the serialized proof
      auto tampered = proof.serialized;
      if (tampered.size() > 20)
         tampered[20] = static_cast<uint8_t>(tampered[20] ^ 0xFF);

      interval_validity_proof ivp;
      ivp.start_height = 100;
      ivp.end_height = 102;
      ivp.start_anchor_hash = start_anchor;
      ivp.end_anchor_hash = end_anchor;
      ivp.stark_proof.assign(tampered.begin(), tampered.end());
      ivp.proving_system = proof.proving_system;

      auto vresult = verify_interval_proof(ivp);
      check(!vresult.valid, "tampered proof: verification fails");
   }

   // --- Empty transitions: generation fails ---
   {
      std::vector<fc::sha256> empty;
      stark_proof proof;
      auto result = generate_interval_proof_stark(
         empty, 100, 100, make_hash(0xAA), make_hash(0xBB), proof);
      check(!result.valid, "empty transitions: generation fails");
   }

   if (failures == 0) {
      std::printf("\nAll STARK backend tests passed.\n");
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   return 1;
}
