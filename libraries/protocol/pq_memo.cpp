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
#include <graphene/protocol/pq_memo.hpp>

#include <fc/io/raw.hpp>
#include <fc/variant.hpp>

#include <algorithm>

namespace {
   const std::string memo_v2_label = "BTS-MEMO-v2";
   constexpr size_t  max_hex_bytes = 1024 * 1024;

   template<typename T>
   void to_hex_variant( const T& value, fc::variant& vo )
   {
      const auto packed = fc::raw::pack( value );
      vo = fc::to_hex( packed.data(), packed.size() );
   }

   /// Strict: valid hex, canonical binary form, no trailing bytes.
   template<typename T>
   void from_hex_variant( const fc::variant& var, T& vo, const char* what )
   {
      const std::string hex = var.as_string();
      FC_ASSERT( hex.size() % 2 == 0 && hex.size() / 2 <= max_hex_bytes, "${w}: invalid length", ("w", what) );
      FC_ASSERT( std::all_of( hex.begin(), hex.end(), []( char c ) { return std::isxdigit( (unsigned char)c ) != 0; } ),
                 "${w}: not a hex string", ("w", what) );
      std::vector<char> data( hex.size() / 2 );
      if( !data.empty() )
         FC_ASSERT( fc::from_hex( hex, data.data(), data.size() ) == data.size(), "${w}: invalid hex", ("w", what) );
      fc::datastream<const char*> ds( data.data(), data.size() );
      fc::raw::unpack( ds, vo );
      FC_ASSERT( ds.remaining() == 0, "${w}: trailing bytes", ("w", what) );
   }
}

namespace graphene { namespace protocol {

void validate_memo_pq_key( const memo_pq_key_type& key )
{
   FC_ASSERT( key.mlkem.size() == fc::pq::kem::public_key_size, "memo_pq_key needs an ML-KEM-1024 key" );
   const std::vector<unsigned char> ek( key.mlkem.begin(), key.mlkem.end() );
   FC_ASSERT( fc::pq::detail::mlkem_check_public_key( ek ), "memo_pq_key: ML-KEM key fails the FIPS 203 check" );
   FC_ASSERT( !key.ecdh.valid() || key.ecdh->valid(), "memo_pq_key: invalid ECDH key" );
}

void memo_data_v2::validate()const
{
   FC_ASSERT( to != fc::sha256(), "Memo v2 needs the recipient's memo key commitment" );
   const auto& cts = message.kem_ciphertexts;
   FC_ASSERT( !cts.empty() && cts.size() <= 3, "Invalid number of hybrid KEM components" );
   for( size_t i = 0; i < cts.size(); ++i )
   {
      FC_ASSERT( fc::pq::hybrid::is_supported( cts[i].id )
                 && cts[i].data.size() == fc::pq::hybrid::ciphertext_size( cts[i].id ),
                 "Invalid hybrid KEM ciphertext" );
      FC_ASSERT( i == 0 || cts[i - 1].id < cts[i].id, "Hybrid KEM components must be unique and ascending" );
   }
   FC_ASSERT( std::any_of( cts.begin(), cts.end(), []( const fc::pq::hybrid::component_ciphertext& c ) {
                 return c.id == fc::pq::hybrid::component::ml_kem_1024; } ),
              "Memo v2 needs an ML-KEM-1024 component" );
}

std::vector<char> memo_v2_aad( const chain_id_type& chain_id, const fc::sha256& from, const fc::sha256& to )
{
   std::vector<char> aad( memo_v2_label.begin(), memo_v2_label.end() );
   aad.insert( aad.end(), chain_id.data(), chain_id.data() + chain_id.data_size() );
   aad.insert( aad.end(), from.data(), from.data() + from.data_size() );
   aad.insert( aad.end(), to.data(), to.data() + to.data_size() );
   return aad;
}

memo_data_v2 seal_memo_v2( const chain_id_type& chain_id, const fc::optional<memo_pq_key_type>& sender,
                           const memo_pq_key_type& recipient, const std::string& text )
{
   memo_data_v2 memo;
   if( sender.valid() )
      memo.from = sender->commitment();
   memo.to = recipient.commitment();
   memo.message = fc::pq::hybrid::seal( recipient, std::vector<char>( text.begin(), text.end() ),
                                        memo_v2_aad( chain_id, memo.from, memo.to ) );
   return memo;
}

std::string open_memo_v2( const chain_id_type& chain_id, const fc::pq::hybrid::private_key& recipient,
                          const memo_data_v2& memo )
{
   FC_ASSERT( recipient.get_public_key().commitment() == memo.to, "The memo is not for this key" );
   const auto plain = fc::pq::hybrid::open( recipient, memo.message, memo_v2_aad( chain_id, memo.from, memo.to ) );
   return std::string( plain.begin(), plain.end() );
}

} } // graphene::protocol

namespace fc { namespace pq { namespace hybrid {

void to_variant( const public_key& var, fc::variant& vo, uint32_t )      { to_hex_variant( var, vo ); }
void from_variant( const fc::variant& var, public_key& vo, uint32_t )
{
   from_hex_variant( var, vo, "memo_pq_key" );
   graphene::protocol::validate_memo_pq_key( vo );
}
void to_variant( const sealed_message& var, fc::variant& vo, uint32_t )  { to_hex_variant( var, vo ); }
void from_variant( const fc::variant& var, sealed_message& vo, uint32_t ) { from_hex_variant( var, vo, "memo_v2" ); }

} } } // fc::pq::hybrid

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::memo_data_v2 )
