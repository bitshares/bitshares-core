/*
 * Copyright (c) 2026 BitShares contributors.
 *
 * The MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef GRAPHENE_CHAIN_H2_ACTIVATION_HPP
#define GRAPHENE_CHAIN_H2_ACTIVATION_HPP

#include <fc/time.hpp>

namespace graphene { namespace chain {

/// HARDFORK_H2_* times are defined in hardfork.d/ via CMake configure.
extern const fc::time_point_sec HARDFORK_H2_BONDS_TIME;
extern const fc::time_point_sec HARDFORK_H2_GATEWAY_TIME;
extern const fc::time_point_sec HARDFORK_H2_PRICE_TIME;

inline bool HARDFORK_H2_BONDS_PASSED( const fc::time_point_sec& now ) { return now >= HARDFORK_H2_BONDS_TIME; }
inline bool HARDFORK_H2_GATEWAY_PASSED( const fc::time_point_sec& now ) { return now >= HARDFORK_H2_GATEWAY_TIME; }
inline bool HARDFORK_H2_PRICE_PASSED( const fc::time_point_sec& now ) { return now >= HARDFORK_H2_PRICE_TIME; }

/// Check that H2 legs are ordered BONDS < GATEWAY < PRICE (BSIP-1 section 6).
bool h2_legs_ordered( const fc::time_point_sec& bonds,
                      const fc::time_point_sec& gateway,
                      const fc::time_point_sec& price );

/// H2 primitive (oracle) leg: only BONDS floor required.
void h2_require_primitives( const fc::time_point_sec& now );

/// H2 gateway custody leg: BONDS + GATEWAY floors required.
void h2_require_gateway_leg( const fc::time_point_sec& now );

/// H2 price feed leg: PRICE floor required.
void h2_require_price_leg( const fc::time_point_sec& now );

/// Returns true if the asset pair has a binding to an H1 price oracle.
bool h2_pair_has_h1_binding( const class asset_object& pair, const class database& d );

/// Track-B (H2) operations are permanently fail-closed on this chain.
/// The H2 hardfork schedule (2029-11-01/12-01/2030-01-01) precedes the PQ
/// fork and would auto-activate on a naive merge. The track_b_enabled()
/// predicate is the single source of truth: it returns false unconditionally.
inline bool track_b_enabled() { return false; }

} } // namespace graphene::chain

#endif // GRAPHENE_CHAIN_H2_ACTIVATION_HPP