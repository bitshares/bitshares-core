#pragma once
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/slhdsa.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/base58.hpp>
#include <fc/io/raw.hpp>
#include <fc/exception/exception.hpp>
#include <cstdint>
#include <vector>
#include <string>
#include <array>

namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// pq_public_key_type is defined in types.hpp. This file provides pack/unpack/pack_size
// codecs for serialization.
//------------------------------------------------------------------------------

// pack/unpack/pack_size for pq_public_key_type (exact-size, no length prefix)
// Placed at file scope (outside graphene::protocol) so that fc::* name lookup
// inside fc::raw resolves to the global fc namespace correctly.
namespace fc { namespace raw {
   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::pq_public_key_type& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      uint8_t tag = v.which();
      s.write( (const char*)&tag, 1 );
      s.write( v.data().data(), v.data().size() );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::protocol::pq_public_key_type& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      uint8_t tag = 0;
      s.read( (char*)&tag, 1 );
      uint32_t data_size = 0;
      switch ( tag ) {
         case 0: data_size = ::fc::mldsa87_public_key::data_size(); break;
         case 1: data_size = 1952; break;  // ML-DSA-65 (reserved)
         case 2: data_size = v.data().empty() ? 32 : v.data().size(); break;  // SLH-DSA variable
         case 3: data_size = 32; break;  // SHA-256 key commitment
         default: FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
      }
      FC_ASSERT( s.remaining() >= data_size, "insufficient bytes for pq_public_key_type" );
      std::vector<char> data( data_size );
      s.read( data.data(), data_size );
      v = graphene::protocol::pq_public_key_type( tag, data );
   }

   inline size_t pack_size( const graphene::protocol::pq_public_key_type& v )
   {
      return 1 + v.data().size();
   }
}} // namespace fc::raw

} } // graphene::protocol
