/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 object encoder framework implementation (§2.3 rule 1).
 */

#include <graphene/chain/cse_field_table.hpp>

#include <fc/exception/exception.hpp>

namespace graphene { namespace chain { namespace cse {

cse_object_codec& cse_object_codec::instance() {
   static cse_object_codec the_instance;
   return the_instance;
}

std::vector<std::pair<uint8_t, uint8_t>> cse_object_codec::include_set() {
   std::vector<std::pair<uint8_t, uint8_t>> types;

   // Protocol space (1.x.x): include 1.2-1.22 excluding 1.0,1.1,1.9,1.11
   const uint8_t proto_include[] = {2,3,4,5,6,7,8,10,12,13,14,15,16,17,18,19,20,21,22};
   for (uint8_t t : proto_include)
      types.push_back({1, t});

   // Implementation space (2.x.x): include 2.0,2.1,2.3-2.6,2.8,2.10-2.18;
   // excluding 2.2,2.7,2.9. Anchor (2.19) is never pruned (§7) but is not
   // listed in §2.1 — its inclusion is a spec decision (SPEC §9 item 8).
   const uint8_t impl_include[] = {0,1,3,4,5,6,8,10,11,12,13,14,15,16,17,18};
   for (uint8_t t : impl_include)
      types.push_back({2, t});

   return types;
}

void cse_object_codec::register_encoder(uint8_t space, uint8_t type,
                                         cse_object_encoder encoder,
                                         cse_field_table table) {
   std::lock_guard<std::mutex> lock(_mutex);
   uint64_t key = ((uint64_t)space << 8) | type;
   auto it = _encoders.find(key);
   if (it != _encoders.end()) {
      // Already registered - update silently
      it->second = std::move(encoder);
      _tables[key] = std::move(table);
      // Rebuild ordered list
      _tables_ordered.clear();
      for (const auto& kv : _tables)
         _tables_ordered.push_back(kv.second);
      return;
   }
   _encoders[key] = std::move(encoder);
   _tables[key] = std::move(table);
   _tables_ordered.push_back(_tables[key]);
}

const cse_object_encoder* cse_object_codec::find_encoder(uint8_t space,
                                                          uint8_t type) const {
   std::lock_guard<std::mutex> lock(_mutex);
   uint64_t key = ((uint64_t)space << 8) | type;
   auto it = _encoders.find(key);
   if (it == _encoders.end()) return nullptr;
   return &it->second;
}

const cse_field_table* cse_object_codec::find_table(uint8_t space,
                                                     uint8_t type) const {
   std::lock_guard<std::mutex> lock(_mutex);
   uint64_t key = ((uint64_t)space << 8) | type;
   auto it = _tables.find(key);
   if (it == _tables.end()) return nullptr;
   return &it->second;
}

bool cse_object_codec::registry_complete() const {
   std::lock_guard<std::mutex> lock(_mutex);
   for (const auto& st : include_set()) {
      uint64_t key = ((uint64_t)st.first << 8) | st.second;
      if (_encoders.find(key) == _encoders.end()) return false;
   }
   return true;
}

std::vector<std::pair<uint8_t, uint8_t>> cse_object_codec::missing_types() const {
   std::lock_guard<std::mutex> lock(_mutex);
   std::vector<std::pair<uint8_t, uint8_t>> missing;
   for (const auto& st : include_set()) {
      uint64_t key = ((uint64_t)st.first << 8) | st.second;
      if (_encoders.find(key) == _encoders.end()) missing.push_back(st);
   }
   return missing;
}

}}} // namespace graphene::chain::cse
