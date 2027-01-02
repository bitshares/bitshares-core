/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 object decoder framework (§2.3 rule 1).
 *
 * Provides a registry of per-type canonical decoders. Each decoder parses
 * canonical body bytes (produced by the matching encoder) and constructs a
 * live database object. Decoders read fields in tag order, matching the
 * encoder.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include <graphene/db/object.hpp>
#include <graphene/protocol/object_id.hpp>

namespace graphene { namespace chain { namespace cse {

/// Canonical decoder function signature for one object type.
///
/// Parses canonical body bytes (everything after the 14-byte object header:
/// type_tag(4) + space(1) + type(1) + instance(8)) and constructs a live
/// database object with the given ID. Returns nullptr if the body is
/// malformed or truncated.
using cse_object_decoder = std::function<std::unique_ptr<graphene::db::object>(
    const std::vector<char>& body,
    uint8_t space,
    uint8_t type,
    uint64_t instance)>;

/// Decoder registry for one (space, type).
class cse_object_decoder_registry {
   public:
      cse_object_decoder_registry() = default;

      /// Returns the singleton registry instance.
   static cse_object_decoder_registry& instance();

   /// Register a decoder for one (space, type).
      /// Throws fc::exception if the type is already registered.
      void register_decoder(uint8_t space, uint8_t type,
                            cse_object_decoder decoder);

      /// Find the decoder for one (space, type). Returns nullptr if not
      /// registered.
      const cse_object_decoder* find_decoder(uint8_t space, uint8_t type) const;

      /// Returns true when every include-set type has a decoder.
      bool registry_complete() const;

      /// Returns the set of include-set (space, type) pairs that lack a
      /// decoder. Empty when `registry_complete()` is true.
      std::vector<std::pair<uint8_t, uint8_t>> missing_types() const;

   private:
      mutable std::mutex _mutex;
      std::map<uint64_t, cse_object_decoder> _decoders;

      static std::vector<std::pair<uint8_t, uint8_t>> include_set();
};

}}} // namespace graphene::chain::cse
