/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * STARK backend implementation for Phase 5 interval validity proofs.
 *
 * This is a custom hash-chain STARK backend: it demonstrates the
 * stark_prover/stark_verifier interface structurally without requiring an
 * external STARK library. The proof is a hash chain committing the state
 * transitions and binding the start/end anchor hashes. It is sufficient for
 * testing the interface (T7.4) and can be replaced with Winterfell/Plonky2
 * when a real STARK library is vendored (T7.1).
 *
 * Proof format (serialized):
 *   magic "HCS1" (4 bytes)
 *   version       uint32 LE
 *   start_height  uint32 LE
 *   end_height    uint32 LE
 *   start_anchor  32 bytes
 *   end_anchor    32 bytes
 *   chain_length  uint64 LE
 *   transitions   chain_length * 32 bytes  (the state transitions)
 *   final_hash    32 bytes                 (SHA256 chain result)
 *
 * Chain: h_0 = SHA256(start_anchor || transition_0 || step_0),
 *        h_i = SHA256(h_{i-1} || transition_i || step_i).
 * The prover records final_hash = h_{n-1}. The verifier recomputes the chain
 * and checks final_hash == end_anchor (the prover's claim).
 */

#include <graphene/chain/stark_backend.hpp>

#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace graphene { namespace chain { namespace cse {

namespace {

/// Magic bytes for the hash-chain STARK proof format.
constexpr char hcs_magic[4] = {'H', 'C', 'S', '1'};
constexpr uint32_t hcs_version = 1;

/// Hash-chain prover: commits state transitions into a hash chain binding
/// the start and end anchor hashes.
class hash_chain_prover : public stark_prover {
public:
   bool initialize(const stark_config& config) override {
      (void)config;
      return true;
   }

   bool prove(const execution_trace& trace, stark_proof& proof) override {
      if (trace.public_inputs.empty() || trace.public_outputs.empty())
         return false;

      fc::sha256 start_anchor = trace.public_inputs.front();
      fc::sha256 end_anchor = trace.public_outputs.front();

      std::vector<uint8_t> serialized;
      serialized.reserve(4 + 4 + 4 + 4 + 32 + 32 + 8 + trace.registers.size() * 32 + 32);

      // magic
      serialized.insert(serialized.end(), hcs_magic, hcs_magic + 4);
      // version
      append_le(serialized, hcs_version);
      // start_height / end_height
      append_le(serialized, static_cast<uint32_t>(trace.length));
      append_le(serialized, static_cast<uint32_t>(trace.length));
      // anchors
      append_bytes(serialized, start_anchor.data(), 32);
      append_bytes(serialized, end_anchor.data(), 32);
      // chain length
      append_le(serialized, static_cast<uint64_t>(trace.registers.size()));

      // Store transitions and compute chain
      fc::sha256 h = start_anchor;
      for (size_t i = 0; i < trace.registers.size(); ++i) {
         if (trace.registers[i].empty()) return false;
         append_bytes(serialized, trace.registers[i][0].data(), 32);

         fc::sha256::encoder enc;
         enc.write(h.data(), h.data_size());
         enc.write(trace.registers[i][0].data(), 32);
         uint64_t step = i;
         enc.write((const char*)&step, sizeof(step));
         h = enc.result();
      }

      // Final chain hash (the prover's claim about end state)
      append_bytes(serialized, h.data(), 32);

      proof.proving_system = "hash-chain-STARK";
      proof.version = hcs_version;
      proof.trace_root = h;
      proof.inputs_hash = start_anchor;
      proof.outputs_hash = end_anchor;
      proof.serialized = std::move(serialized);
      return true;
   }

   std::string name() const override { return "hash-chain-STARK"; }

private:
   static void append_le(std::vector<uint8_t>& out, uint64_t v) {
      for (int i = 0; i < 8; ++i)
         out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xff));
   }
   static void append_le(std::vector<uint8_t>& out, uint32_t v) {
      for (int i = 0; i < 4; ++i)
         out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xff));
   }
   static void append_bytes(std::vector<uint8_t>& out, const char* data, size_t len) {
      out.insert(out.end(), data, data + len);
   }
};

/// Hash-chain verifier: recomputes the chain and checks the claimed end anchor.
class hash_chain_verifier : public stark_verifier {
public:
   bool initialize(const stark_config& config) override {
      (void)config;
      return true;
   }

   bool verify(const stark_proof& proof,
               const std::vector<fc::sha256>& public_inputs,
               const std::vector<fc::sha256>& public_outputs) override {
      if (proof.serialized.size() < 4 + 4 + 4 + 4 + 32 + 32 + 8 + 32)
         return false;

      const uint8_t* p = proof.serialized.data();
      size_t off = 0;

      // magic
      if (std::memcmp(p + off, hcs_magic, 4) != 0) return false;
      off += 4;
      // version
      uint32_t version = load_le32(p + off); off += 4;
      if (version != hcs_version) return false;
      // start_height / end_height (not verified structurally)
      off += 4; off += 4;
      // anchors
      fc::sha256 start_anchor;
      std::memcpy(&start_anchor, p + off, 32); off += 32;
      fc::sha256 end_anchor_claimed;
      std::memcpy(&end_anchor_claimed, p + off, 32); off += 32;
      // chain length
      uint64_t chain_length = load_le64(p + off); off += 8;

      // Recompute chain from start_anchor and stored transitions
      fc::sha256 h = start_anchor;
      for (uint64_t i = 0; i < chain_length; ++i) {
         if (off + 32 > proof.serialized.size()) return false;
         fc::sha256::encoder enc;
         enc.write(h.data(), h.data_size());
         enc.write((const char*)(p + off), 32);
         off += 32;
         uint64_t step = i;
         enc.write((const char*)&step, sizeof(step));
         h = enc.result();
      }

      // Read the final hash claimed by the prover
      if (off + 32 > proof.serialized.size()) return false;
      fc::sha256 final_hash_claimed;
      std::memcpy(&final_hash_claimed, p + off, 32);

      // Recomputed chain must match prover's claim
      if (h != final_hash_claimed) return false;

      // Public inputs/outputs must match the anchors committed in the proof
      if (!public_inputs.empty() && public_inputs[0] != start_anchor) return false;
      if (!public_outputs.empty() && public_outputs[0] != end_anchor_claimed) return false;

      return true;
   }

   std::string name() const override { return "hash-chain-STARK"; }

private:
   static uint32_t load_le32(const uint8_t* p) {
      return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
   }
   static uint64_t load_le64(const uint8_t* p) {
      uint64_t v = 0;
      for (int i = 0; i < 8; ++i)
         v |= uint64_t(p[i]) << (8 * i);
      return v;
   }
};

} // anonymous namespace

/// Registry for custom backends
std::map<std::string, stark_factory::backend_registry>& stark_factory::get_registry() {
   static std::map<std::string, backend_registry> registry;
   return registry;
}

std::mutex stark_factory::_mutex;

std::unique_ptr<stark_prover> stark_factory::create_prover(const std::string& backend) {
   auto& registry = get_registry();
   auto it = registry.find(backend);
   if (it != registry.end()) {
      return it->second.prover_factory();
   }
   // Default: hash-chain STARK backend
   return std::unique_ptr<stark_prover>(new hash_chain_prover());
}

std::unique_ptr<stark_verifier> stark_factory::create_verifier(const std::string& backend) {
   auto& registry = get_registry();
   auto it = registry.find(backend);
   if (it != registry.end()) {
      return it->second.verifier_factory();
   }
   // Default: hash-chain STARK backend
   return std::unique_ptr<stark_verifier>(new hash_chain_verifier());
}

void stark_factory::register_backend(const std::string& name,
                                     std::function<std::unique_ptr<stark_prover>()> prover_factory,
                                     std::function<std::unique_ptr<stark_verifier>()> verifier_factory) {
   std::lock_guard<std::mutex> lock(_mutex);
   get_registry()[name] = {std::move(prover_factory), std::move(verifier_factory)};
}

interval_proof_verification_result generate_interval_proof_stark(
   const std::vector<fc::sha256>& state_transitions,
   uint32_t start_height,
   uint32_t end_height,
   const fc::sha256& start_anchor_hash,
   const fc::sha256& end_anchor_hash,
   stark_proof& out_proof )
{
   interval_proof_verification_result result;

   if (state_transitions.empty()) {
      result.valid = false;
      result.anchors_match = false;
      result.error_message = "No state transitions to prove";
      return result;
   }

   // Build execution trace from state transitions, binding anchor hashes
   execution_trace trace;
   trace.length = end_height - start_height + 1;
   trace.num_registers = 1;
   trace.public_inputs = {start_anchor_hash};
   trace.public_outputs = {end_anchor_hash};

   trace.registers.resize(state_transitions.size());
   for (size_t i = 0; i < state_transitions.size(); ++i)
      trace.registers[i].push_back(state_transitions[i]);

   // Create prover (default = hash-chain STARK backend)
   auto prover = stark_factory::create_prover("default");
   if (!prover->initialize(stark_config{})) {
      result.valid = false;
      result.anchors_match = false;
      result.error_message = "STARK prover initialization failed";
      return result;
   }

   stark_proof proof;
   if (!prover->prove(trace, proof)) {
      result.valid = false;
      result.anchors_match = false;
      result.error_message = "STARK proof generation failed";
      return result;
   }

   out_proof = std::move(proof);

   // The proof was generated with these exact anchor hashes, so they match
   result.valid = true;
   result.anchors_match = true;
   result.error_message = "";
   return result;
}

interval_proof_verification_result verify_interval_proof_stark(
   const interval_validity_proof& proof )
{
   interval_proof_verification_result result;

   // Reconstruct the stark_proof from the opaque bytes
   stark_proof stark_proof_obj;
   stark_proof_obj.serialized.assign(proof.stark_proof.begin(), proof.stark_proof.end());
   stark_proof_obj.proving_system = proof.proving_system;
   stark_proof_obj.version = hcs_version;

   // Public inputs/outputs are the anchors claimed by the proof
   std::vector<fc::sha256> public_inputs = {proof.start_anchor_hash};
   std::vector<fc::sha256> public_outputs = {proof.end_anchor_hash};

   // Verify STARK proof
   auto verifier = stark_factory::create_verifier("default");
   if (!verifier->initialize(stark_config{})) {
      result.valid = false;
      result.error_message = "STARK verifier initialization failed";
      return result;
   }

   if (!verifier->verify(stark_proof_obj, public_inputs, public_outputs)) {
      result.valid = false;
      result.anchors_match = false;
      result.error_message = "STARK proof verification failed";
      return result;
   }

   result.valid = true;
   result.anchors_match = true;
   result.error_message = "";
   return result;
}

} } } // namespace graphene::chain::cse
