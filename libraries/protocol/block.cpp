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
#include <fc/io/raw.hpp>
#include <fc/crypto/pq.hpp>
#include <cstring>
#include <algorithm>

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
         _signee = fc::ecc::public_key( witness_signature, digest(), true/*enforce canonical*/ );
      return _signee;
   }

   void signed_block_header::sign( const fc::ecc::private_key& signer )
   {
      witness_signature = signer.sign_compact( digest() );
   }

   digest_type signed_block_header::pq_digest()const
   {
      static const char domain[] = "BTS-BLOCK-PQ/v1";
      block_header h( *this );
      h.extensions.value.pq_witness_signatures.reset();
      digest_type::encoder enc;
      enc.write( domain, sizeof( domain ) - 1 );
      fc::raw::pack( enc, h );
      return enc.result();
   }

   void signed_block_header::sign_pq( const vector<fc::pq::private_key>& keys )
   {
      if( keys.empty() )
      {
         extensions.value.pq_witness_signatures.reset();
         return;
      }
      const digest_type d = pq_digest();
      vector<pq_signature> sigs;
      for( const auto& k : keys )
      {
         FC_ASSERT( k.valid(), "Empty post-quantum signing key" );
         pq_signature s;
         s.public_key = k.get_public_key();
         s.signature = k.sign( d );
         sigs.push_back( std::move( s ) );
      }
      extensions.value.pq_witness_signatures = std::move( sigs );
   }

   flat_set<public_key_type> signed_block_header::pq_signees( const flat_set<uint8_t>& disabled_schemes )const
   {
      flat_set<public_key_type> result;
      if( !extensions.value.pq_witness_signatures.valid() )
         return result;
      const auto& sigs = *extensions.value.pq_witness_signatures;
      FC_ASSERT( !sigs.empty(), "Empty post-quantum witness signature list" );
      const digest_type d = pq_digest();
      for( const auto& s : sigs )
      {
         const auto k = s.provided_key( d, disabled_schemes );
         FC_ASSERT( k.valid(), "Invalid post-quantum witness signature" );
         FC_ASSERT( result.insert( *k ).second, "Duplicate post-quantum witness signature" );
      }
      return result;
   }

   bool signed_block_header::validate_signee( const fc::ecc::public_key& expected_signee )const
   {
      return signee() == expected_signee;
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

   void signed_block::store_v2_signatures()
   {
      vector<trx_v2_signatures> sidecar;
      for( uint32_t i = 0; i < transactions.size(); ++i )
      {
         if( !transactions[i].is_v2() )
            continue;
         FC_ASSERT( transactions[i].signatures.empty(), "A v2 transaction carries all signatures in v2_signatures" );
         sidecar.push_back( trx_v2_signatures{ i, transactions[i].v2_signatures } );
      }
      if( sidecar.empty() )
         extensions.value.v2_signatures.reset();
      else
         extensions.value.v2_signatures = std::move( sidecar );
   }

   void signed_block::attach_v2_signatures()
   {
      for( auto& trx : transactions )
         trx.v2_signatures.clear();
      if( !extensions.value.v2_signatures.valid() )
         return;
      const auto& sidecar = *extensions.value.v2_signatures;
      FC_ASSERT( !sidecar.empty(), "Empty v2 signature extension" );
      int64_t last = -1;
      for( const auto& entry : sidecar )
      {
         FC_ASSERT( static_cast<int64_t>( entry.trx_in_block ) > last,
                    "v2 signatures must be strictly ordered by transaction index" );
         last = entry.trx_in_block;
         FC_ASSERT( entry.trx_in_block < transactions.size(), "v2 signatures for a missing transaction" );
         FC_ASSERT( !entry.signatures.empty(), "Empty v2 signature list" );
         auto& trx = transactions[ entry.trx_in_block ];
         FC_ASSERT( trx.signatures.empty(), "A v2 transaction must not carry v1 signatures" );
         trx.v2_signatures = entry.signatures;
      }
   }

   bool signed_block::has_v2_signatures()const
   {
      return extensions.value.v2_signatures.valid();
   }
fc::sha256 pq_history_leaf( const block_id_type& id )
{
   char buf[ 1 + sizeof( id._hash ) ];
   buf[0] = 0x00;
   memcpy( buf + 1, id._hash, sizeof( id._hash ) );
   return fc::pq::sha3_256( buf, sizeof( buf ) );
}

fc::sha256 pq_history_node( const fc::sha256& left, const fc::sha256& right )
{
   char buf[ 1 + 2 * 32 ];
   buf[0] = 0x01;
   memcpy( buf + 1, left.data(), 32 );
   memcpy( buf + 33, right.data(), 32 );
   return fc::pq::sha3_256( buf, sizeof( buf ) );
}

void pq_history_append( vector<fc::sha256>& frontier, uint64_t count, const fc::sha256& leaf )
{
   frontier.push_back( leaf );
   // every trailing set bit of count is a perfect subtree of the same size: merge them
   for( uint64_t k = count; ( k & 1 ) != 0; k >>= 1 )
   {
      FC_ASSERT( frontier.size() >= 2, "Inconsistent history frontier" );
      const fc::sha256 right = frontier.back();
      frontier.pop_back();
      frontier.back() = pq_history_node( frontier.back(), right );
   }
}

fc::sha256 pq_history_root( const vector<fc::sha256>& frontier )
{
   if( frontier.empty() )
      return fc::sha256();
   fc::sha256 acc = frontier.back();
   for( size_t i = frontier.size() - 1; i > 0; --i )
      acc = pq_history_node( frontier[i - 1], acc );
   return acc;
}

fc::sha256 pq_history_root_of( const vector<block_id_type>& ids )
{
   if( ids.empty() )
      return fc::sha256();
   vector<fc::sha256> level;
   level.reserve( ids.size() );
   for( const auto& id : ids )
      level.push_back( pq_history_leaf( id ) );
   while( level.size() > 1 )
   {
      vector<fc::sha256> next;
      for( size_t i = 0; i + 1 < level.size(); i += 2 )
         next.push_back( pq_history_node( level[i], level[i + 1] ) );
      if( level.size() % 2 == 1 )
         next.push_back( level.back() );   // odd node promoted unchanged
      level = std::move( next );
   }
   return level.front();
}

} }

namespace fc {
   template<>
   void to_variant<graphene::protocol::block_header_extensions>(
                    const graphene::protocol::extension<graphene::protocol::block_header_extensions>& value,
                    fc::variant& var, uint32_t max_depth )
   {
      if( !value.value.v2_signatures.valid() && !value.value.pq_witness_signatures.valid()
          && !value.value.history_anchor.valid() )
      {
         var = fc::variants();
         return;
      }
      graphene_extension_to_variant_visitor<graphene::protocol::block_header_extensions>
            vtor( value.value, max_depth );
      fc::reflector<graphene::protocol::block_header_extensions>::visit( vtor );
      var = vtor.mvo;
   }
}

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::pq_history_anchor )
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::block_header)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::signed_block_header)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::signed_block)
