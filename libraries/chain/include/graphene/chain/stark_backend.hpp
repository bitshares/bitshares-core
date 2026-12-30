/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * STARK backend interface for Phase 5 interval validity proofs.
 *
 * This file defines the interface for STARK proving/verification.
 * A real implementation would link against a STARK library (e.g., Winterfell,
 * Plonky2, or a custom STARK implementation).
 */

#pragma once

#include <cstdint>
#include <vector>
#include <string>
#include <memory>
#include <mutex>
#include <map>
#include <functional>

#include <fc/crypto/sha256.hpp>

#include <graphene/chain/interval_proof.hpp>

namespace graphene { namespace chain { namespace cse {

/// Configuration for STARK proving system
struct stark_config {
   /// Security parameter (bits of security)
   uint32_t security_bits = 128;
   
   /// Field modulus (for STARK field)
   std::string field_modulus = "340282366920938463463374607431768211457"; // 2^128 - 2^8 + 1 (Goldilocks)
   
   /// Maximum trace length (number of steps)
   uint64_t max_trace_length = 1 << 20; // ~1M steps
   
   /// Number of queries for FRI
   uint32_t fri_queries = 32;
   
   /// Hash function for Merkle trees
   std::string hash_function = "SHA-256";
   
   /// Whether to use GPU acceleration (if available)
   bool use_gpu = false;
};

/// Execution trace for STARK proving
struct execution_trace {
   /// Number of steps in the trace
   uint64_t length = 0;
   
   /// Number of registers per step
   uint32_t num_registers = 0;
   
   /// Trace data: [step][register] = value
   std::vector<std::vector<fc::sha256>> registers;
   
   /// Public inputs (initial state)
   std::vector<fc::sha256> public_inputs;
   
   /// Public outputs (final state)
   std::vector<fc::sha256> public_outputs;
};

/// STARK proof object
struct stark_proof {
   /// Proving system identifier
   std::string proving_system = "STARK";
   
   /// STARK protocol version
   uint32_t version = 1;
   
   /// Root of execution trace Merkle tree
   fc::sha256 trace_root;
   
   /// FRI proof data
   std::vector<uint8_t> fri_proof;
   
   /// Query proofs
   std::vector<std::vector<uint8_t>> query_proofs;
   
   /// Public inputs hash
   fc::sha256 inputs_hash;
   
   /// Public outputs hash
   fc::sha256 outputs_hash;
   
   /// Serialized proof bytes
   std::vector<uint8_t> serialized;
};

/// STARK prover interface
class stark_prover {
public:
   virtual ~stark_prover() = default;
   
   /// Initialize prover with configuration
   virtual bool initialize(const stark_config& config) = 0;
   
   /// Prove execution trace is valid
   /// Returns true on success, fills proof object
   virtual bool prove(const execution_trace& trace, stark_proof& proof) = 0;
   
   /// Get proving system name
   virtual std::string name() const = 0;
};

/// STARK verifier interface
class stark_verifier {
public:
   virtual ~stark_verifier() = default;
   
   /// Initialize verifier with configuration
   virtual bool initialize(const stark_config& config) = 0;
   
   /// Verify STARK proof
   /// Returns true if proof is valid
   virtual bool verify(const stark_proof& proof, 
                        const std::vector<fc::sha256>& public_inputs,
                        const std::vector<fc::sha256>& public_outputs) = 0;
   
   /// Get verifying system name
   virtual std::string name() const = 0;
};

/// Factory for creating STARK prover/verifier
class stark_factory {
public:
   static std::unique_ptr<stark_prover> create_prover(const std::string& backend = "default");
   static std::unique_ptr<stark_verifier> create_verifier(const std::string& backend = "default");
   
   /// Register a custom backend
   static void register_backend(const std::string& name,
                                 std::function<std::unique_ptr<stark_prover>()> prover_factory,
                                 std::function<std::unique_ptr<stark_verifier>()> verifier_factory);

private:
   struct backend_registry {
      std::function<std::unique_ptr<stark_prover>()> prover_factory;
      std::function<std::unique_ptr<stark_verifier>()> verifier_factory;
   };
   
   static std::map<std::string, backend_registry>& get_registry();
   static std::mutex _mutex;
};

/// Generate interval validity proof using STARK
interval_proof_verification_result generate_interval_proof_stark(
   const std::vector<fc::sha256>& state_transitions,
   uint32_t start_height,
   uint32_t end_height,
   const fc::sha256& start_anchor_hash,
   const fc::sha256& end_anchor_hash,
   stark_proof& out_proof );

/// Verify interval validity proof using STARK
interval_proof_verification_result verify_interval_proof_stark(
   const interval_validity_proof& proof );

} } } // namespace graphene::chain::cse
