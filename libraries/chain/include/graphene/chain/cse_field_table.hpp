/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 object encoder framework (§2.3 rule 1).
 *
 * Provides a registry of per-type canonical encoders. Each include-set
 * object type registers an explicit field list with pinned numeric tags,
 * emitted ascending by tag. The registry reports whether every include-set
 * type has an encoder; no state digest is produced until it is complete.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <graphene/protocol/object_id.hpp>
#include <graphene/chain/cse_encoding.hpp>

namespace graphene { namespace chain { namespace cse {

/// Canonical encoder function signature for one object type.
///
/// Receives a live database object and writes its canonical body bytes
/// into the encoder sink. The body does NOT include the object ID — that
/// is prepended by `compute_leaf` separately (§2.4).
using cse_object_encoder = std::function<void(const graphene::db::object&,
                                              cse_encoder&)>;

/// Field table entry: one field's tag, name, and exclusion status.
struct cse_field_entry {
   uint8_t  tag;           // pinned numeric field tag (ascending within type)
   std::string name;       // reflected field name (for completeness testing)
   bool     excluded;      // true if listed in the exclusion registry
   std::string exclude_reason; // human-readable why excluded
};

/// Field table for one (space, type): ordered list of pinned fields.
struct cse_field_table {
   uint8_t space = 0;
   uint8_t type = 0;
   std::vector<cse_field_entry> fields;
};

/// Registry of per-type encoders and their field tables.
///
/// Registration happens once at startup. `cse_registry_complete()` returns
/// true only when every type in the CSE include set (§2.1) has an encoder.
/// `encode_state(db)` refuses to return a digest while incomplete.
class cse_object_codec {
   public:
      cse_object_codec() = default;

      /// Returns the singleton codec instance.
   static cse_object_codec& instance();

   /// Register an encoder + field table for one (space, type).
      /// Throws fc::exception if the type is already registered.
      void register_encoder(uint8_t space, uint8_t type,
                            cse_object_encoder encoder,
                            cse_field_table table);

      /// Find the registered encoder for one (space, type). Returns nullptr
      /// if not registered.
      const cse_object_encoder* find_encoder(uint8_t space, uint8_t type) const;

      /// Find the field table for one (space, type). Returns nullptr if not
      /// registered.
      const cse_field_table* find_table(uint8_t space, uint8_t type) const;

      /// Returns true when every include-set type has an encoder.
      bool registry_complete() const;

      /// Returns the set of include-set (space, type) pairs that lack an
      /// encoder. Empty when `registry_complete()` is true.
      std::vector<std::pair<uint8_t, uint8_t>> missing_types() const;

      /// Returns the field tables in registration order.
      const std::vector<cse_field_table>& tables() const { return _tables_ordered; }

   private:
      mutable std::mutex _mutex;
      std::map<uint64_t, cse_object_encoder> _encoders;
      std::map<uint64_t, cse_field_table> _tables;
      std::vector<cse_field_table> _tables_ordered;

      // The CSE include set (§2.1): protocol 1.2-1.22 excluding 1.0,1.1,1.9,1.11;
      // implementation 2.0,2.1,2.3-2.6,2.8,2.10-2.18 excluding 2.2,2.7,2.9.
      static std::vector<std::pair<uint8_t, uint8_t>> include_set();
};

}}} // namespace graphene::chain::cse
