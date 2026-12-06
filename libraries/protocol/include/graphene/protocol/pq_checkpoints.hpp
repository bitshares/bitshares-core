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

#include <graphene/protocol/block.hpp>
#include <graphene/protocol/pq.hpp>

namespace graphene { namespace protocol {

   /**
    * BSIP PQ-C section 6: the v2 id of a block, SHA3-256( "BTS-BLOCK/v2" || pack(signed_block) ).
    * It covers the whole block, transactions and all signatures included, because the legacy
    * block id and the transaction Merkle root are only 160 bits long.
    */
   fc::sha256 pq_block_id_v2( const signed_block& block );

   /**
    * BSIP PQ-C section 6: checkpoints (block number -> v2 id) that a release ships, signed by
    * the release keys.
    */
   struct pq_release_checkpoints
   {
      chain_id_type                    chain_id;
      string                           release;       ///< release name, e.g. "8.0.0"
      flat_map<uint32_t, fc::sha256>   checkpoints;   ///< block number -> pq_block_id_v2()
      vector<pq_signature>             signatures;
      extensions_type                  extensions;    ///< must be empty

      /// SHA3-256( "BTS-CHECKPOINTS/v1" || pack(chain_id) || pack(release) || pack(checkpoints) )
      digest_type digest()const;

      /// Appends signatures with @p keys over digest()
      void sign( const vector<fc::pq::private_key>& keys );

      /**
       * Checks the checkpoints against the release keys (commitments): the chain id matches,
       * no extensions, every signature is valid and by a distinct release key, at least
       * @p threshold of them, and both families (lattice and hash-based) sign, so that a
       * break of one family alone cannot forge checkpoints. Throws fc::assert_exception.
       */
      void verify( const chain_id_type& expected_chain_id, const flat_set<public_key_type>& release_keys,
                   uint32_t threshold )const;
   };

   /// The smallest threshold accepted for release checkpoints: one signature of each family
   constexpr uint32_t pq_release_min_threshold = 2;

} } // graphene::protocol

FC_REFLECT( graphene::protocol::pq_release_checkpoints, (chain_id)(release)(checkpoints)(signatures)(extensions) )
