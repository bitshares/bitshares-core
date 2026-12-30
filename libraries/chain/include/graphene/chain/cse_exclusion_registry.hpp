#pragma once
/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 Exclusion Registry (§2.3 rule 8, §10 Phase 0).
 *
 * Versioned registry of object fields that are non-consensus and MUST be
 * excluded from the Canonical State Encoding. Ships with the spec and with
 * test vectors. Every language implementation consults the same registry so
 * that all nodes agree on exactly which bytes are hashed.
 *
 * Non-consensus fields are derivable, operator-local, or history-only
 * (e.g. operation history, transaction history, cached UI values). Including
 * them would make the digest depend on non-consensus state and break
 * cross-node digest agreement.
 *
 * Note: std::map is used (not unordered_map) so iteration order is
 * deterministic. This container only affects lookup, not digest output, but
 * deterministic iteration keeps the registry itself reproducible.
 */

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace graphene { namespace chain { namespace cse {

/// A single excluded field, identified by object type and field name.
struct exclusion_entry {
    uint8_t  space;      // object space (1 = protocol, 2 = implementation)
    uint8_t  type;       // object type within space
    uint64_t instance;   // 0 means "all instances of this type"
    std::string field;   // field name (as it appears in the C++ struct)
    std::string reason;  // human-readable why it is non-consensus
};

/// The registry. Versioned: any change to the include/exclude sets requires
/// a new version and regenerating test vectors.
class exclusion_registry {
    public:
        static constexpr uint8_t current_version = 1;

        exclusion_registry();

        /// Returns true if (space,type,instance,field) is excluded.
        bool is_excluded(uint8_t space, uint8_t type, uint64_t instance,
                         const std::string& field) const;

        /// Returns the registry version.
        uint8_t version() const { return _version; }

    private:
        uint8_t _version;
        // Key: packed(space,type,instance). instance == 0 means wildcard
        // (all instances of the type). value: sorted field names.
        std::map<uint64_t, std::vector<std::string>> _by_type;
};

}}} // namespace graphene::chain::cse
