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
#include <graphene/protocol/transaction_v2.hpp>
#include <graphene/protocol/exceptions.hpp>

#include <fc/io/raw.hpp>

namespace graphene { namespace protocol {

namespace {
   const char v2_domain[] = "BTS-TX/v2";
}

v2_signature_limits v2_signature_limits::from_options( const fc::optional<pq_chain_options>& o )
{
   v2_signature_limits l;
   if( o.valid() )
   {
      l.max_pq_signatures = o->max_pq_signatures_per_trx;
      l.max_signature_bytes = o->maximum_transaction_signature_size;
      l.disabled_pq_schemes = o->disabled_pq_schemes;
   }
   return l;
}

digest_type signed_transaction_v2::sig_digest_v2( const chain_id_type& chain_id )const
{
   digest_type::encoder enc;
   fc::raw::pack( enc, chain_id );
   enc.write( v2_domain, sizeof( v2_domain ) - 1 );
   fc::raw::pack( enc, static_cast<const transaction&>( *this ) );
   return enc.result();
}

void signed_transaction_v2::sign( const private_key_type& key, const chain_id_type& chain_id )
{
   signatures.emplace_back( key.sign_compact( sig_digest_v2( chain_id ) ) );
}

void signed_transaction_v2::sign( const fc::pq::private_key& key, const chain_id_type& chain_id )
{
   FC_ASSERT( key.valid(), "Empty post-quantum private key" );
   pq_signature s;
   s.public_key = key.get_public_key();
   s.signature = key.sign( sig_digest_v2( chain_id ) );
   signatures.emplace_back( std::move( s ) );
}

uint64_t signed_transaction_v2::signature_bytes()const
{
   return fc::raw::pack_size( signatures );
}

std::map<fc::pq::scheme, uint32_t> signed_transaction_v2::pq_signatures_per_scheme()const
{
   std::map<fc::pq::scheme, uint32_t> result;
   for( const auto& s : signatures )
      if( s.is_type<pq_signature>() )
         ++result[ s.get<pq_signature>().public_key.get_scheme() ];
   return result;
}

flat_set<public_key_type> signed_transaction_v2::get_signature_keys( const chain_id_type& chain_id,
                                                                     const v2_signature_limits& limits )const
{ try {
   // 1. sizes and counts, before any cryptography
   uint32_t pq_count = 0;
   for( const auto& s : signatures )
      if( s.is_type<pq_signature>() )
         ++pq_count;
   FC_ASSERT( pq_count <= limits.max_pq_signatures, "Too many post-quantum signatures: ${n} > ${max}",
              ("n", pq_count)("max", limits.max_pq_signatures) );
   FC_ASSERT( signature_bytes() <= limits.max_signature_bytes, "Signatures too large: ${n} > ${max} bytes",
              ("n", signature_bytes())("max", limits.max_signature_bytes) );

   // 2. structure and disabled schemes
   for( const auto& s : signatures )
   {
      if( !s.is_type<pq_signature>() )
         continue;
      const auto& p = s.get<pq_signature>();
      p.validate();
      FC_ASSERT( limits.disabled_pq_schemes.count( static_cast<uint8_t>( p.public_key.get_scheme() ) ) == 0,
                 "Signature of disabled post-quantum scheme ${s}",
                 ("s", fc::pq::get_scheme_info( p.public_key.get_scheme() ).name) );
   }

   const digest_type d = sig_digest_v2( chain_id );
   flat_set<public_key_type> result;
   auto add = [&result]( const public_key_type& k ) {
      GRAPHENE_ASSERT( result.insert( k ).second, tx_duplicate_sig, "Duplicate Signature detected" );
   };

   // 3. ECDSA, 4. lattice, 5. hash-based: cheapest verification first
   for( const auto& s : signatures )
      if( s.is_type<signature_type>() )
         add( fc::ecc::public_key( s.get<signature_type>(), d ) );
   for( const auto fam : { fc::pq::family::lattice, fc::pq::family::hash_based } )
   {
      for( const auto& s : signatures )
      {
         if( !s.is_type<pq_signature>() )
            continue;
         const auto& p = s.get<pq_signature>();
         if( fc::pq::get_scheme_info( p.public_key.get_scheme() ).fam != fam )
            continue;
         const auto k = p.provided_key( d, limits.disabled_pq_schemes );
         GRAPHENE_ASSERT( k.valid(), tx_irrelevant_sig, "Invalid post-quantum signature" );
         add( *k );
      }
   }
   return result;
} FC_CAPTURE_AND_RETHROW() }

void signed_transaction_v2::verify_authority( const chain_id_type& chain_id, const v2_signature_limits& limits,
                                              const std::function<const authority*(account_id_type)>& get_active,
                                              const std::function<const authority*(account_id_type)>& get_owner,
                                              const custom_authority_lookup& get_custom,
                                              bool allow_non_immediate_owner,
                                              bool ignore_custom_operation_required_auths,
                                              uint32_t max_recursion )const
{ try {
   graphene::protocol::verify_authority( operations, get_signature_keys( chain_id, limits ), get_active, get_owner,
                                         get_custom, allow_non_immediate_owner,
                                         ignore_custom_operation_required_auths, max_recursion );
} FC_CAPTURE_AND_RETHROW() }

} } // graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::signed_transaction_v2 )
