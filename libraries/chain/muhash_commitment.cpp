/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * MuHash multiset accumulator commitment implementation (§3).
 */

#include <graphene/chain/muhash_commitment.hpp>

#include <fc/crypto/sha512.hpp>

#include <cstring>
#include <stdexcept>
#include <iostream>

namespace graphene { namespace chain { namespace cse {

namespace {

const boost::multiprecision::cpp_int modulus_3072 =
    (boost::multiprecision::cpp_int(1) << 3072) - 1103717;

} // anonymous namespace

const boost::multiprecision::cpp_int muhash_modulus = modulus_3072;

muhash_commitment::muhash_commitment() = default;

namespace {

/// RFC 8439 ChaCha20 quarter-round.
uint32_t rotl(uint32_t v, int c) {
    return (v << c) | (v >> (32 - c));
}

void quarter_round(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    a += b; d = rotl(d ^ a, 16);
    c += d; b = rotl(b ^ c, 12);
    b += a; d = rotl(d ^ b, 8);
    a += c; b = rotl(b ^ a, 7);
}

/// ChaCha20 block function (RFC 8439 §2.3).
/// Produces 64 bytes of keystream from key, counter, and 12-byte nonce.
void chacha20_block(const uint8_t key[32], uint32_t counter,
                    const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t state[16];
    // Constants: "expand 32-byte k"
    state[0] = 0x61707865; state[1] = 0x3320646e;
    state[2] = 0x79622d32; state[3] = 0x6b206574;
    // Key (8 little-endian words)
    for (int i = 0; i < 8; ++i)
        state[4 + i] = (uint32_t)key[4 * i] |
                       ((uint32_t)key[4 * i + 1] << 8) |
                       ((uint32_t)key[4 * i + 2] << 16) |
                       ((uint32_t)key[4 * i + 3] << 24);
    // Counter
    state[12] = counter;
    // Nonce (3 little-endian words)
    for (int i = 0; i < 3; ++i)
        state[13 + i] = (uint32_t)nonce[4 * i] |
                        ((uint32_t)nonce[4 * i + 1] << 8) |
                        ((uint32_t)nonce[4 * i + 2] << 16) |
                        ((uint32_t)nonce[4 * i + 3] << 24);

    uint32_t working[16];
    std::memcpy(working, state, sizeof(working));

    // 20 rounds = 10 double rounds.
    for (int i = 0; i < 10; ++i) {
        // Column rounds.
        quarter_round(working[0], working[4], working[8], working[12]);
        quarter_round(working[1], working[5], working[9], working[13]);
        quarter_round(working[2], working[6], working[10], working[14]);
        quarter_round(working[3], working[7], working[11], working[15]);
        // Diagonal rounds.
        quarter_round(working[0], working[5], working[10], working[15]);
        quarter_round(working[1], working[6], working[11], working[12]);
        quarter_round(working[2], working[7], working[8], working[13]);
        quarter_round(working[3], working[4], working[9], working[14]);
    }

    // Add original state, output little-endian bytes.
    for (int i = 0; i < 16; ++i) {
        uint32_t v = working[i] + state[i];
        out[4 * i] = (uint8_t)(v & 0xff);
        out[4 * i + 1] = (uint8_t)((v >> 8) & 0xff);
        out[4 * i + 2] = (uint8_t)((v >> 16) & 0xff);
        out[4 * i + 3] = (uint8_t)((v >> 24) & 0xff);
    }
}

/// Encrypt `nbytes` zero bytes with ChaCha20 (counter starts at 0).
void chacha20_encrypt_zeros(const uint8_t key[32], const uint8_t nonce[12],
                            size_t nbytes, uint8_t* out) {
    size_t offset = 0;
    uint32_t counter = 0;
    uint8_t block[64];
    while (offset < nbytes) {
        chacha20_block(key, counter, nonce, block);
        size_t take = nbytes - offset;
        if (take > 64) take = 64;
        std::memcpy(out + offset, block, take);
        offset += take;
        ++counter;
    }
}

} // anonymous namespace

boost::multiprecision::cpp_int muhash_commitment::expand_element(
    const fc::sha256& leaf) const {
    // sha512_trunc256(leaf): first 32 bytes of SHA-512, per BSIP §3.1.
    // This is not the FIPS 180-4 SHA-512/256 function.
    fc::sha512::encoder enc;
    enc.write((const char*)leaf.data(), 32);
    fc::sha512 full = enc.result();
    uint8_t key[32];
    std::memcpy(key, full.data(), 32);

    // ChaCha20_expand: encrypt 384 zero bytes with key + 12-byte nonce (all
    // zeros). Stream cipher -> keystream = element bytes.
    uint8_t nonce[12] = {0};
    uint8_t out[muhash_element_bytes];
    chacha20_encrypt_zeros(key, nonce, muhash_element_bytes, out);

    // Interpret output bytes as a big-endian integer, reduce mod modulus.
    boost::multiprecision::cpp_int element = 0;
    for (size_t i = 0; i < muhash_element_bytes; ++i) {
        element = element * 256 + out[i];
    }
    return element % muhash_modulus;
}

boost::multiprecision::cpp_int muhash_commitment::modinv(
    const boost::multiprecision::cpp_int& a,
    const boost::multiprecision::cpp_int& m) {
    // Extended Euclidean algorithm.
    boost::multiprecision::cpp_int old_r = a, r = m;
    boost::multiprecision::cpp_int old_s = 1, s = 0;
    while (r != 0) {
        boost::multiprecision::cpp_int q = old_r / r;
        boost::multiprecision::cpp_int tmp = old_r - q * r;
        old_r = r; r = tmp;
        tmp = old_s - q * s;
        old_s = s; s = tmp;
    }
    // old_r == gcd(a, m). Must be 1 for inverse to exist.
    if (old_r != 1) throw std::runtime_error("modinv: no inverse");
    // old_s may be negative; bring into [0, m).
    boost::multiprecision::cpp_int result = old_s % m;
    if (result < 0) result += m;
    return result;
}

void muhash_commitment::insert(const fc::sha256& leaf) {
    boost::multiprecision::cpp_int element = expand_element(leaf);
    _state.num = (_state.num * element) % muhash_modulus;
    _state.dirty = true;
}
void muhash_commitment::remove(const fc::sha256& leaf) {
    boost::multiprecision::cpp_int element = expand_element(leaf);
    _state.den = (_state.den * element) % muhash_modulus;
    _state.dirty = true;
}

void muhash_commitment::modify(const fc::sha256& old_leaf,
                               const fc::sha256& new_leaf) {
    remove(old_leaf);
    insert(new_leaf);
}

fc::sha256 muhash_commitment::finalize() const {
    if (!_state.dirty) {
        // Empty set: num=1, den=1 -> result = 1 -> SHA256(1).
    }
    boost::multiprecision::cpp_int inv_den = modinv(_state.den, muhash_modulus);
    boost::multiprecision::cpp_int result = (_state.num * inv_den) % muhash_modulus;

    // Serialize result as exactly 384-byte big-endian, then SHA256.
    // Extract bytes little-endian via repeated division, then reverse.
    std::vector<uint8_t> le_bytes;
    boost::multiprecision::cpp_int tmp = result;
    while (tmp > 0) {
        le_bytes.push_back(static_cast<uint8_t>(tmp % 256));
        tmp /= 256;
    }
    std::vector<uint8_t> bytes(muhash_element_bytes, 0);
    size_t n = le_bytes.size();
    // Place most-significant byte first (big-endian), right-aligned in the
    // 384-byte buffer with leading zeros.
    size_t start = bytes.size() - n;
    for (size_t i = 0; i < n; ++i) {
        bytes[start + i] = le_bytes[n - 1 - i];
    }

    fc::sha256::encoder enc;
    enc.write((const char*)bytes.data(), bytes.size());
    return enc.result();
}

}}} // namespace graphene::chain::cse
