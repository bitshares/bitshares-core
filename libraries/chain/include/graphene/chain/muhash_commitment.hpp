#pragma once
/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * MuHash multiset accumulator commitment (§3).
 *
 * Order-independent, associative accumulator. Rolling mode folds at every
 * object create/modify/remove; sweep mode is a standalone full canonical
 * pass. Both MUST produce identical output — that equality is the primary
 * conformance test (§3.2).
 *
 * Math (§3.1):
 *   element  = ChaCha20_expand( SHA512_256(leaf) )        // 3072-bit
 *   insert   : num = num * element  mod (2^3072 - 1103717)
 *   remove   : den = den * element  mod (2^3072 - 1103717)
 *   modify   : remove(old_leaf); insert(new_leaf)
 *   finalize : SHA256( num * modinv(den) )
 *
 * One modular inverse at finalize. Constant cost per object change. No
 * compact inclusion/exclusion proofs in the base design (§3.3).
 */

#pragma once

#include <cstdint>
#include <vector>

#include <boost/multiprecision/cpp_int.hpp>

#include <fc/crypto/sha256.hpp>

namespace graphene { namespace chain { namespace cse {

/// MuHash modulus: 2^3072 - 1103717 (§3.1).
extern const boost::multiprecision::cpp_int muhash_modulus;

/// Size in bytes of a MuHash element (3072 bits).
static constexpr size_t muhash_element_bytes = 384;

/// Accumulator state. num and den are kept reduced mod modulus.
struct muhash_state {
    boost::multiprecision::cpp_int num = 1;
    boost::multiprecision::cpp_int den = 1;
    bool dirty = false;  // true if any insert/remove has occurred
};

class muhash_commitment {
    public:
        muhash_commitment();

        /// Fold one leaf into the accumulator (insert).
        void insert(const fc::sha256& leaf);

        /// Remove one leaf from the accumulator.
        void remove(const fc::sha256& leaf);

        /// Modify: remove old leaf, insert new leaf.
        void modify(const fc::sha256& old_leaf, const fc::sha256& new_leaf);

        /// Finalize: SHA256( num * modinv(den) mod modulus ).
        fc::sha256 finalize() const;

        /// Whether any insert/remove has occurred.
        bool dirty() const { return _state.dirty; }

    private:
        muhash_state _state;

        /// Expand a leaf hash into a 3072-bit element:
        ///   element = ChaCha20_expand(SHA512_256(leaf)) mod modulus
        boost::multiprecision::cpp_int expand_element(const fc::sha256& leaf) const;

        /// Modular inverse via extended Euclidean algorithm.
        static boost::multiprecision::cpp_int modinv(
            const boost::multiprecision::cpp_int& a,
            const boost::multiprecision::cpp_int& m);
};

}}} // namespace graphene::chain::cse
