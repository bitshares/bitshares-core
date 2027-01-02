/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * CSE-1 Canonical State Encoder implementation (§2).
 */

#include <graphene/chain/cse_encoding.hpp>

#include <cstring>

namespace graphene { namespace chain { namespace cse {

const char* cse_domain_separator = "BTS/CSE/1";

void cse_encoder::write_le(uint64_t v, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        _buf.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
}

void cse_encoder::write_u8(uint8_t v)  { _buf.push_back(static_cast<char>(v)); }
void cse_encoder::write_u16(uint16_t v) { write_le(v, 2); }
void cse_encoder::write_u32(uint32_t v) { write_le(v, 4); }
void cse_encoder::write_u64(uint64_t v) { write_le(v, 8); }
void cse_encoder::write_i64(int64_t v)  {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    write_le(bits, 8);
}

void cse_encoder::write_bytes(const char* data, size_t len) {
    _buf.insert(_buf.end(), data, data + len);
}

void cse_encoder::write_tag(uint8_t tag) { write_u8(tag); }

void cse_encoder::write_object_id(uint8_t space, uint8_t type, uint64_t instance) {
    write_u8(space);
    write_u8(type);
    write_u64(instance);
}

void cse_encoder::write_object_id(const ::graphene::db::object_id_type& id) {
    write_object_id(id.space(), id.type(), id.instance());
}

void cse_encoder::write_optional_present() { write_u8(0x01); }
void cse_encoder::write_optional_absent()  { write_u8(0x00); }

void cse_encoder::write_set_size(uint64_t n)  { write_u64(n); }
void cse_encoder::write_map_size(uint64_t n)  { write_u64(n); }

void cse_encoder::write_extension_tag(uint16_t tag) { write_u16(tag); }
void cse_encoder::write_extension_length(uint16_t len) { write_u16(len); }

fc::sha256 cse_encoder::hash_leaf(uint8_t space, uint8_t type,
                                  uint64_t instance,
                                  const std::vector<char>& body) {
    return compute_leaf(space, type, instance, body);
}

fc::sha256 compute_leaf(uint8_t space, uint8_t type, uint64_t instance,
                        const std::vector<char>& canonical_body) {
    fc::sha256::encoder enc;
    // Domain separator (§2.4)
    enc.write(cse_domain_separator, std::strlen(cse_domain_separator));
    // Object ID inside the leaf so an object cannot be relocated between IDs
    // without changing the digest (§2.4).
    enc.write((const char*)&space, 1);
    enc.write((const char*)&type, 1);
    uint64_t inst_le = instance;
    enc.write((const char*)&inst_le, 8);
    // Canonical body.
    enc.write(canonical_body.data(), canonical_body.size());
    return enc.result();
}

}}} // namespace graphene::chain::cse
