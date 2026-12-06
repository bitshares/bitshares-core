/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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
#include <graphene/protocol/transaction.hpp>

namespace graphene { namespace protocol {

   /// The v2 signatures of one transaction of a block (BSIP PQ-A sections 4 and 5)
   struct trx_v2_signatures
   {
      uint32_t              trx_in_block = 0;   ///< index into signed_block::transactions
      vector<any_signature> signatures;
   };

   /// BSIP PQ-C section 6: the history anchor
   struct pq_history_anchor
   {
      /// Root of the SHA3-256 Merkle tree over the ids of all blocks before the anchor block
      /// (pq_history_root())
      fc::sha256      v1_history_root;
      /// Hash of the chain state at the end of the last block before HF-PQ1 (BSIP PQ-C-1,
      /// database::compute_pq_state_hash())
      fc::sha256      state_hash;
      extensions_type extensions;
   };

   /// PQ-C section 6: leaf of the history tree, SHA3-256( 0x00 || block_id )
   fc::sha256 pq_history_leaf( const block_id_type& id );
   /// PQ-C section 6: inner node of the history tree, SHA3-256( 0x01 || left || right )
   fc::sha256 pq_history_node( const fc::sha256& left, const fc::sha256& right );
   /**
    * PQ-C section 6, incremental form of the history tree: @p frontier holds the roots of the
    * perfect subtrees of the first @p count leaves (one per set bit of @p count, largest first).
    * Appends @p leaf as leaf number count + 1.
    */
   void pq_history_append( vector<fc::sha256>& frontier, uint64_t count, const fc::sha256& leaf );
   /// The root of the tree that @p frontier describes; odd nodes are promoted unchanged, so it
   /// equals the level-by-level construction. All zero for an empty tree.
   fc::sha256 pq_history_root( const vector<fc::sha256>& frontier );
   /// The root over @p ids, built level by level (reference construction)
   fc::sha256 pq_history_root_of( const vector<block_id_type>& ids );

   struct block_header_extensions
   {
      /// Segregated signatures of the v2 transactions in the block, strictly ordered by
      /// trx_in_block (HF-PQ1). Part of the header, so the witness signature and the block id
      /// cover them.
      optional< vector<trx_v2_signatures> > v2_signatures;
      /// Signatures of the block producer with all of its post-quantum signing keys (BSIP PQ-A
      /// section 5, HF-PQ1), over signed_block_header::pq_digest(). The ECDSA witness signature
      /// and the block id cover them.
      optional< vector<pq_signature> >      pq_witness_signatures;
      /// The history anchor (BSIP PQ-C section 6): only in the first block at or after HF-PQ1
      /// whose producer has post-quantum signing keys
      optional< pq_history_anchor >         history_anchor;
   };

   class block_header
   {
   public:
      digest_type                   digest()const;
      block_id_type                 previous;
      uint32_t                      block_num()const { return num_from_id(previous) + 1; }
      fc::time_point_sec            timestamp;
      witness_id_type               witness;
      checksum_type                 transaction_merkle_root;
      // Note: when we need to add data to `extensions`, remember to review `database::_generate_block()`.
      //       More info in https://github.com/bitshares/bitshares-core/issues/1136
      /// Binary compatible with the former extensions_type while empty (a single zero byte)
      extension<block_header_extensions> extensions;

      virtual ~block_header() = default;

      static uint32_t num_from_id(const block_id_type& id);
   };

   class signed_block_header : public block_header
   {
   public:
      const block_id_type&       id()const;
      const fc::ecc::public_key& signee()const;
      void                       sign( const fc::ecc::private_key& signer );
      bool                       validate_signee( const fc::ecc::public_key& expected_signee )const;

      /// SHA-256( "BTS-BLOCK-PQ/v1" || pack(header without pq_witness_signatures) )
      digest_type                pq_digest()const;
      /// Sets pq_witness_signatures (call before sign(), which covers them)
      void                       sign_pq( const vector<fc::pq::private_key>& keys );
      /// The commitments of the keys that produced pq_witness_signatures; throws on an invalid
      /// or duplicate signature, or one of a disabled scheme
      flat_set<public_key_type>  pq_signees( const flat_set<uint8_t>& disabled_schemes = {} )const;

      signature_type             witness_signature;

      signed_block_header() = default;
      explicit signed_block_header( const block_header& header ) : block_header( header ) {}
   protected:
      mutable fc::ecc::public_key _signee;
      mutable block_id_type       _block_id;
   };

   class signed_block : public signed_block_header
   {
   public:
      const checksum_type& calculate_merkle_root()const;
      vector<processed_transaction> transactions;

      /// Moves the v2 signatures of the transactions into the header extension (block producer).
      void store_v2_signatures();

      /// Checks the header extension (strict order, valid indexes, non-empty lists, no v1
      /// signatures on v2 transactions) and copies it into the transactions' v2_signatures,
      /// clearing them for all other transactions.
      void attach_v2_signatures();

      /// true if the header extension carries v2 signatures
      bool has_v2_signatures()const;
   protected:
      mutable checksum_type   _calculated_merkle_root;
   };

} } // graphene::protocol

namespace fc {
   /// Keep the JSON form of an empty block extension as before ("extensions": [])
   template<>
   void to_variant<graphene::protocol::block_header_extensions>(
                    const graphene::protocol::extension<graphene::protocol::block_header_extensions>& value,
                    fc::variant& var, uint32_t max_depth );
}

FC_REFLECT( graphene::protocol::trx_v2_signatures, (trx_in_block)(signatures) )
FC_REFLECT( graphene::protocol::pq_history_anchor, (v1_history_root)(state_hash)(extensions) )
FC_REFLECT( graphene::protocol::block_header_extensions, (v2_signatures)(pq_witness_signatures)(history_anchor) )
FC_REFLECT( graphene::protocol::block_header, (previous)(timestamp)(witness)(transaction_merkle_root)(extensions) )
FC_REFLECT_DERIVED( graphene::protocol::signed_block_header, (graphene::protocol::block_header), (witness_signature) )
FC_REFLECT_DERIVED( graphene::protocol::signed_block, (graphene::protocol::signed_block_header), (transactions) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::pq_history_anchor )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::block_header)
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::signed_block_header)
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::signed_block)
