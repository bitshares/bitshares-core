#pragma once
/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 Canonical State Encoder (§2).
 *
 * Byte-precise encoder for consensus state. Every implementation must
 * reproduce this byte for byte; a mismatch means two nodes holding identical
 * state compute different digests.
 *
 * Encoding rules (§2.3):
 *   1. Explicit versioned per-type field list with fixed numeric tags,
 *      ordered ascending by tag. Never reflection order or header position.
 *   2. Fixed-width little-endian scalars. share_type as int64. No varints.
 *   3. Object IDs as (u8 space, u8 type, u64 instance).
 *   4. Optionals as presence byte + value when present; absent fields are
 *      omitted, never zero-filled.
 *   5. Sets and maps sorted by canonical byte ordering of the encoded
 *      element, deduplicated.
 *   6. static_variant tags pinned by spec, not header position.
 *   7. Extensions encoded as tag-length-value; unknown tags rejected, not
 *      skipped.
 *   8. Fields marked non-consensus in the exclusion registry are excluded.
 *   9. IDs never renumbered.
 *
 * Leaf encoding (§2.4):
 *   leaf = SHA256("BTS/CSE/1" || u8 space || u8 type || u64 instance
 *                  || canonical_body)
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <fc/crypto/sha256.hpp>

#include <graphene/protocol/object_id.hpp>
#include <graphene/chain/cse_exclusion_registry.hpp>

namespace graphene { namespace chain { namespace cse {

/// Domain separator prepended to every leaf hash (§2.4).
extern const char* cse_domain_separator;

/// Encoder sink: writes little-endian bytes, tags, IDs, optionals, sets,
/// maps, and extensions. All multi-byte integers are written little-endian.
class cse_encoder {
    public:
        cse_encoder() = default;

        const std::vector<char>& buffer() const { return _buf; }

        // --- fixed-width little-endian scalars (§2.3 rule 2) ---
        void write_u8(uint8_t v);
        void write_u16(uint16_t v);
        void write_u32(uint32_t v);
        void write_u64(uint64_t v);
        void write_i64(int64_t v);       // share_type as int64

        // raw bytes
        void write_bytes(const char* data, size_t len);

        // --- field tag (§2.3 rule 1: fixed numeric tag, ascending) ---
        void write_tag(uint8_t tag);

        // --- object ID (§2.3 rule 3): (u8 space, u8 type, u64 instance) ---
        void write_object_id(uint8_t space, uint8_t type, uint64_t instance);
        void write_object_id(const ::graphene::db::object_id_type& id);

        // --- optional (§2.3 rule 4: presence byte; absent omitted) ---
        // Caller writes write_optional_present() then the value, or omits the
        // field entirely when absent. write_optional_absent() is provided for
        // completeness but the canonical form omits absent fields.
        void write_optional_present();   // 0x01
        void write_optional_absent();    // 0x00

        // --- set / map (§2.3 rule 5: sorted by canonical byte order,
        //     deduplicated) ---
        // Caller is responsible for sorting/dedup before calling write_set.
        void write_set_size(uint64_t n);
        void write_map_size(uint64_t n);

        // --- extensions (§2.3 rule 7: TLV; unknown tags rejected) ---
        void write_extension_tag(uint16_t tag);
        void write_extension_length(uint16_t len);

        // --- SHA256 leaf hash (§2.4) ---
        static fc::sha256 hash_leaf(uint8_t space, uint8_t type,
                                    uint64_t instance,
                                    const std::vector<char>& body);

    private:
        std::vector<char> _buf;

        void write_le(uint64_t v, size_t n);
};

/// Compute the leaf hash for an object (§2.4):
///   leaf = SHA256("BTS/CSE/1" || space || type || instance || canonical_body)
fc::sha256 compute_leaf(uint8_t space, uint8_t type, uint64_t instance,
                        const std::vector<char>& canonical_body);

}}} // namespace graphene::chain::cse
