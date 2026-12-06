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
#pragma once

/**
 * Post-quantum protocol building blocks (BSIP PQ-A, HF-PQ1). None of this is used by consensus
 * before HARDFORK_PQ1_TIME.
 *
 * - Key commitments: a post-quantum key is referenced on chain by a 33-byte public_key_type
 *   whose first byte is 0x10 + scheme id, followed by SHA3-256 of the key. Compressed
 *   secp256k1 keys start with 0x02 / 0x03, so the first byte tells the two apart. Authorities,
 *   account objects and key indexes keep their layout.
 * - pq_signature: carries the full public key (post-quantum schemes have no key recovery) and
 *   provides the commitment of that key if both pinned verifiers accept the signature.
 * - Dual-family rule (PQ-A section 6) and signature fees (section 7).
 */

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/types.hpp>

#include <fc/crypto/pq.hpp>

#include <functional>
#include <map>

namespace graphene { namespace protocol {

   /// Text form of a commitment: GRAPHENE_ADDRESS_PREFIX followed by this, then base58.
   constexpr const char* pq_key_text_infix = "PQ";

   /// true if the key is a post-quantum key commitment (first byte 0x11 ... 0x1f)
   bool is_pq_commitment( const public_key_type& key );

   /// The scheme of a commitment if it names a scheme known to this node, otherwise empty.
   /// Unknown ids in the reserved range are valid commitments that no signature can provide yet.
   fc::optional<fc::pq::scheme> pq_commitment_scheme( const public_key_type& key );

   /// public_key_type holding the commitment of a post-quantum public key
   public_key_type pq_commitment_key( const fc::pq::public_key& key );

   /**
    * Post-quantum signature of a transaction or block (PQ-A section 3). The scheme is encoded
    * in both fields (fc::pq encoding: scheme byte, length, exact-size data) and must match.
    * Deserialization rejects any size other than the scheme's exact size before allocating.
    */
   struct pq_signature
   {
      fc::pq::public_key public_key;
      fc::pq::signature  signature;
      extensions_type    extensions;   ///< must be empty under HF-PQ1

      /// Structural checks: known scheme, matching schemes, no extensions.
      void validate()const;

      /// The key this signature provides for @p digest: the commitment of public_key, if the
      /// scheme is not disabled and both pinned verifiers accept the signature. A
      /// disagreement between them counts as invalid (fc::pq keeps the counter).
      fc::optional<public_key_type> provided_key( const digest_type& digest,
                                                  const flat_set<uint8_t>& disabled_schemes = {} )const;

      friend bool operator==( const pq_signature& a, const pq_signature& b )
      { return a.public_key == b.public_key && a.signature == b.signature; }
   };

   /// One entry of a v2 transaction's or block's signature list (PQ-A section 4)
   typedef fc::static_variant< signature_type, pq_signature > any_signature;

   /**
    * Dual-family rule (PQ-A section 6), a linear sufficient condition: an authority is
    * dual-family if neither the lattice family alone nor the hash-based family alone can
    * reach its threshold. ECDSA keys and address authorities belong to neither post-quantum
    * family and count towards both. An account authority counts towards a family if the
    * account's active authority can be satisfied by that family alone (recursively, up to
    * @p max_depth); beyond the depth limit it counts towards both (conservative).
    */
   using authority_lookup = std::function<const authority*( account_id_type )>;

   /// true if @p auth can reach its threshold with signatures of family @p fam alone
   bool can_be_satisfied_by_family( const authority& auth, fc::pq::family fam,
                                    const authority_lookup& get_active, uint32_t max_depth );

   bool is_dual_family_authority( const authority& auth, const authority_lookup& get_active,
                                  uint32_t max_depth );

   /// Plan section 8.5 (migration KPIs, not used by consensus): true if @p auth can reach its
   /// threshold with secp256k1 signatures alone (keys and addresses), i.e. the authority is not
   /// migrated. Account authorities count if their active authority can (recursively, up to
   /// @p max_depth); beyond the limit and for missing accounts they count (conservative).
   bool can_be_satisfied_by_ecdsa( const authority& auth, const authority_lookup& get_active, uint32_t max_depth );

   /// PQ-B section 4: delay of value-moving operations of accounts that lost a family (72 h)
   constexpr uint32_t pq_family_loss_delay = 72 * 60 * 60;

   /**
    * PQ-B section 4, "remaining family alone suffices": if @p auth is dual-family and has keys
    * of @p disabled_schemes (all of one family, section 2), the authority used for signature
    * checking: those keys removed and the threshold lowered by their weight, so the remaining
    * family can reach it alone. Nothing if the rule does not apply: not dual-family or no key
    * of a disabled scheme. The disabled family cannot reach the lowered threshold alone (its
    * weight was below the threshold before, and both drop by the same amount); this is checked
    * again as a safeguard. Only keys directly in @p auth count; account authorities keep their
    * weight.
    */
   fc::optional<authority> pq_remaining_family_authority( const authority& auth,
                                                          const flat_set<uint8_t>& disabled_schemes,
                                                          const authority_lookup& get_active,
                                                          uint32_t max_depth );

   /// PQ-B section 4: true if @p auth has a key of @p disabled_schemes and cannot reach its
   /// threshold without such keys, even if every other key and account approves
   bool pq_authority_needs_disabled_scheme( const authority& auth, const flat_set<uint8_t>& disabled_schemes );

   /**
    * Signature fees (PQ-A section 7): fee = sum over schemes of count(scheme) * fee(scheme),
    * added to the required fee of the transaction's first operation. Sizes are fixed per
    * scheme, so the fee is known before signing.
    */
   struct pq_fee_parameters
   {
      /// fee per signature, by scheme id; schemes not listed use default_fee
      flat_map<uint8_t, share_type> fee_per_signature;
      share_type                    default_fee = 0;
   };

   share_type pq_signature_fee( const std::map<fc::pq::scheme, uint32_t>& signatures_per_scheme,
                                const pq_fee_parameters& params );

   /// PQ-B section 6: a signature fee may not exceed this multiple of the transfer fee
   constexpr uint32_t pq_signature_fee_cap_multiplier = 10;

   /// PQ-B section 6: every fee per signature (and the default) must be at most
   /// pq_signature_fee_cap_multiplier * @p transfer_fee (the fee of a transfer without memo).
   void validate_pq_fee_cap( const pq_fee_parameters& params, share_type transfer_fee );

   /**
    * Post-quantum chain parameters (chain_parameters extension "pq_options"), settable by the
    * committee from HF-PQ1 on.
    */
   struct pq_chain_options
   {
      pq_fee_parameters signature_fees;                     ///< PQ-A section 7
      /// PQ-B section 1: a pq_signature of a scheme in this set provides no key
      flat_set<uint8_t> disabled_pq_schemes;
      uint16_t          max_pq_signatures_per_trx = 16;     ///< PQ-A section 4
      uint32_t          maximum_transaction_signature_size = 65536;  ///< PQ-A section 4

      /// Static checks: known scheme ids, non-negative fees, at most one family disabled
      /// (PQ-B section 2, rule 1), non-zero limits.
      void validate()const;
   };

   /// PQ-B section 2, rule 2: a committee proposal must not add hash-based ids to
   /// disabled_pq_schemes (only a hardfork or a canary proof can).
   void validate_pq_options_change( const fc::optional<pq_chain_options>& current,
                                    const fc::optional<pq_chain_options>& proposed );

   /// true if @p schemes contains ids of both post-quantum families (only a canary can cause this)
   bool both_pq_families_disabled( const flat_set<uint8_t>& schemes );

   /**
    * Canaries (PQ-B section 5). A canary is identified by the fc::pq scheme id of its key, or by
    * pq_canary_secp256k1 for the secp256k1 canary.
    */
   constexpr uint8_t pq_canary_secp256k1 = 0;

   /// Blocks between a canary claim and its effect (PQ-B section 5.3; decided in plan section 13 Q7)
   constexpr uint32_t pq_canary_delay_blocks = 100;

   /// The published seed S of PQ-B section 5.1. Placeholder: the HF-PQ1 release replaces it with
   /// the hash of a Bitcoin block whose height the release candidate announces (plan section 13 Q7).
   extern const char* const pq_canary_seed;

   struct pq_canary
   {
      uint8_t         id = 0;          ///< fc::pq scheme id, or pq_canary_secp256k1
      std::string     account_name;    ///< e.g. "canary-mldsa65"
      public_key_type key;             ///< commitment of the canary key, or the secp256k1 key
   };

   /// The seven canaries, derived from pq_canary_seed (computed once)
   const vector<pq_canary>& pq_canaries();

   // is_value_moving_operation() is declared in operations.hpp

} } // graphene::protocol

FC_REFLECT( graphene::protocol::pq_signature, (public_key)(signature)(extensions) )
FC_REFLECT( graphene::protocol::pq_fee_parameters, (fee_per_signature)(default_fee) )
FC_REFLECT( graphene::protocol::pq_chain_options,
            (signature_fees)(disabled_pq_schemes)(max_pq_signatures_per_trx)(maximum_transaction_signature_size) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pq_signature )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pq_fee_parameters )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pq_chain_options )
