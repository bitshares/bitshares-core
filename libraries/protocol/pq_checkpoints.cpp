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
#include <graphene/protocol/pq_checkpoints.hpp>

#include <fc/crypto/pq.hpp>
#include <fc/io/raw.hpp>

namespace graphene { namespace protocol {

fc::sha256 pq_block_id_v2( const signed_block& block )
{
   fc::pq::sha3_256_encoder enc;
   const std::string domain = "BTS-BLOCK/v2";
   enc.write( domain.data(), domain.size() );
   const vector<char> packed = fc::raw::pack( block );
   enc.write( packed.data(), packed.size() );
   return enc.result();
}

digest_type pq_release_checkpoints::digest()const
{
   fc::pq::sha3_256_encoder enc;
   const std::string domain = "BTS-CHECKPOINTS/v1";
   enc.write( domain.data(), domain.size() );
   for( const vector<char>& part : { fc::raw::pack( chain_id ), fc::raw::pack( release ), fc::raw::pack( checkpoints ) } )
      enc.write( part.data(), part.size() );
   return enc.result();
}

void pq_release_checkpoints::sign( const vector<fc::pq::private_key>& keys )
{
   const digest_type d = digest();
   for( const auto& k : keys )
   {
      FC_ASSERT( k.valid(), "Empty release key" );
      pq_signature s;
      s.public_key = k.get_public_key();
      s.signature = k.sign( d );
      signatures.push_back( std::move( s ) );
   }
}

void pq_release_checkpoints::verify( const chain_id_type& expected_chain_id,
                                     const flat_set<public_key_type>& release_keys, uint32_t threshold )const
{
   FC_ASSERT( threshold >= pq_release_min_threshold, "Release checkpoint threshold ${t} is below ${m}",
              ("t", threshold)("m", pq_release_min_threshold) );
   FC_ASSERT( !release_keys.empty(), "No release keys are configured" );
   FC_ASSERT( chain_id == expected_chain_id, "Release checkpoints are for chain ${c}, not ${e}",
              ("c", chain_id)("e", expected_chain_id) );
   FC_ASSERT( extensions.empty(), "Unknown release checkpoint extension" );
   const digest_type d = digest();
   flat_set<public_key_type> signers;
   flat_set<fc::pq::family> families;
   for( const auto& s : signatures )
   {
      const auto key = s.provided_key( d );
      FC_ASSERT( key.valid(), "Invalid release checkpoint signature" );
      FC_ASSERT( release_keys.count( *key ), "Release checkpoints signed by unknown key ${k}", ("k", *key) );
      FC_ASSERT( signers.insert( *key ).second, "Release key ${k} signed twice", ("k", *key) );
      families.insert( fc::pq::get_scheme_info( s.public_key.get_scheme() ).fam );
   }
   FC_ASSERT( signers.size() >= threshold, "Release checkpoints have ${n} signatures, ${t} required",
              ("n", signers.size())("t", threshold) );
   FC_ASSERT( families.count( fc::pq::family::lattice ) && families.count( fc::pq::family::hash_based ),
              "Release checkpoints need signatures of both families (lattice and hash-based)" );
}

} } // graphene::protocol
