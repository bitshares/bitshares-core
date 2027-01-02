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
#include <boost/endian/conversion.hpp>
#include <graphene/protocol/block.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/io/raw.hpp>
#include <algorithm>
#include <cstring>
#include <fc/crypto/hybrid.hpp>

namespace graphene { namespace protocol {
   digest_type block_header::digest()const
   {
      return digest_type::hash(*this);
   }

   uint32_t block_header::num_from_id(const block_id_type& id)
   {
      return boost::endian::endian_reverse(id._hash[0].value());
   }

   const block_id_type& signed_block_header::id()const
   {
      // Format-keyed caching: recompute if serialization format changed
      if( _block_id_format != fc::raw::get_pq_format() )
      {
         _block_id = block_id_type();
         _block_id_format = fc::raw::get_pq_format();
      }
      if( 0 == _block_id._hash[0].value() )
      {
         auto tmp = fc::sha224::hash( *this );
         tmp._hash[0] = boost::endian::endian_reverse(block_num()); // store the block num in the ID, 160 bits is plenty for the hash
         static_assert( sizeof(tmp._hash[0]) == 4, "should be 4 bytes" );
         memcpy(_block_id._hash, tmp._hash, std::min(sizeof(_block_id), sizeof(tmp)));
      }
      return _block_id;
   }

   const fc::ecc::public_key& signed_block_header::signee()const
   {
      if( !_signee.valid() )
      {
         auto d = digest();
         const auto& compact_sig = witness_signature;
         _signee = fc::ecc::public_key( compact_sig, d, true );
      }
      return _signee;
   }

   void signed_block_header::sign( const fc::ecc::private_key& signer )
   {
      witness_signature = signer.sign_compact( digest() );
   }

   bool signed_block_header::validate_signee( const fc::ecc::public_key& expected_signee )const
   {
      return signee() == expected_signee;
   }

   fc::sha256 signed_block_header::pq_signing_digest( const fc::sha256& chain_id,
                                                      const pq_public_key_type& pq_key )const
   {
      // Digest the full signed_block_header with the PQ signature cleared so
      // signing and validation agree regardless of whether the PQ signature is
      // already attached. The state_anchor is included in the packed bytes
      // per Spec M.6, binding it into the PQ signature so it cannot be tampered
      // with after signing. Use explicitly current format so the digest does not
      // depend on the caller's thread-local serialization state.
      signed_block_header copy = *this;
      copy.witness_pq_signature.value = pq_signature_type();

      fc::raw::scoped_pq_format scope( fc::raw::pq_format::current );
      // Pack the entire signed_block_header (including state_anchor) and hash it.
      std::vector<char> packed = fc::raw::pack( copy );
      fc::sha256 header_digest = fc::sha256::hash( packed.data(), packed.size() );

      // Block PQ digest: SHA-256("BTS-PQ-BLOCK/v1" || chain_id || header_digest ||
      // witness_sig || witness_pq_key_id). The domain string is 15 bytes with no
      // trailing NUL (Spec Appendix F.4).
      fc::sha256::encoder enc;
      const char* domain = "BTS-PQ-BLOCK/v1";
      enc.write( domain, 15 );
      enc.write( (const char*)chain_id.data(), 32 );
      enc.write( (const char*)header_digest.data(), 32 );
      enc.write( (const char*)witness_signature.data(), 65 );
      fc::sha256 key_id = pq_key.key_id();
      enc.write( (const char*)key_id.data(), 32 );
      return enc.result();
   }

   void signed_block_header::sign_pq( const fc::mldsa87_private_key& signer,
                                       const fc::sha256& chain_id,
                                       const pq_public_key_type& pq_key )
   {
      fc::sha256 block_pq_digest = pq_signing_digest( chain_id, pq_key );

      auto sig = signer.sign( std::vector<char>( block_pq_digest.data(),
                                                 block_pq_digest.data() + 32 ) );
      witness_pq_signature.value = pq_signature_type( 0, pq_key.key_id(), sig );
   }

   bool signed_block_header::validate_pq_signee( const fc::sha256& chain_id,
                                                  const pq_public_key_type& expected_pq_key )const
   {
      // Spec M.4: only ML-DSA-87 is a consensus block signature type today.
      if( expected_pq_key.which() != 0 )
         return false;
      if( expected_pq_key.data().size() != fc::ML_DSA_87_PUBLIC_KEY_SIZE )
         return false;

      const pq_signature_type& pq_sig = witness_pq_signature.value;
      if( pq_sig.which() != 0 )
         return false;
      if( pq_sig.key_ref() != expected_pq_key.key_id() )
         return false;
      if( pq_sig.sig().size() != fc::ML_DSA_87_SIGNATURE_SIZE )
         return false;

      fc::sha256 block_pq_digest = pq_signing_digest( chain_id, expected_pq_key );

      fc::mldsa87_public_key pub_key( expected_pq_key.data() );
      fc::verify_result result = fc::pq_dual_verify(
         pub_key,
         std::vector<char>( block_pq_digest.data(), block_pq_digest.data() + 32 ),
         pq_sig.sig() );

      // Dual verification must be available and both backends must agree.
      return result.verified();
   }

   const checksum_type& signed_block::calculate_merkle_root()const
   {
      static const checksum_type empty_checksum;
      if( transactions.size() == 0 ) 
         return empty_checksum;

      if( 0 == _calculated_merkle_root._hash[0].value() )
      {
         vector<digest_type> ids;
         ids.resize( transactions.size() );
         for( uint32_t i = 0; i < transactions.size(); ++i )
            ids[i] = transactions[i].merkle_digest();

         vector<digest_type>::size_type current_number_of_hashes = ids.size();
         while( current_number_of_hashes > 1 )
         {
            // hash ID's in pairs
            uint32_t i_max = current_number_of_hashes - (current_number_of_hashes&1);
            uint32_t k = 0;

            for( uint32_t i = 0; i < i_max; i += 2 )
               ids[k++] = digest_type::hash( std::make_pair( ids[i], ids[i+1] ) );

            if( current_number_of_hashes&1 )
               ids[k++] = ids[i_max];
            current_number_of_hashes = k;
         }
         _calculated_merkle_root = checksum_type::hash( ids[0] );
      }
      return _calculated_merkle_root;
   }
} }

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::block_header)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::signed_block_header)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::signed_block)
