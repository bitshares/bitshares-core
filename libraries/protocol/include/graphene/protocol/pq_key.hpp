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
// pq_public_key_type: new post-quantum key type with stable tags.
//   0 = ML-DSA-87 (2592 B public key)
//   1 = ML-DSA-65 (1952 B public key, reserved, not implemented)
//   2 = SLH-DSA (32/64 B key, agility registry only)
//   3 = SHA-256 key commitment (32 B)
// New address prefixes (BTSMLD for ML-DSA, BTSKEM for ML-KEM encapsulation keys)
// with SHA-384-truncated checksums replace RIPEMD-160 checksums for new key encodings.
//------------------------------------------------------------------------------
struct pq_public_key_type
{
   uint8_t  _tag = 0;   // 0=ML-DSA-87, 1=ML-DSA-65(reserved), 2=SLH-DSA, 3=SHA-256 commitment
   std::vector<char> _data;

   pq_public_key_type() : _tag(0) {}
   pq_public_key_type( uint8_t tag, const std::vector<char>& data ) : _tag(tag), _data(data) {}
   pq_public_key_type( uint8_t tag, const char* data, size_t size ) : _tag(tag), _data(data, data + size) {}

   uint8_t  which() const { return _tag; }
   const std::vector<char>& data() const { return _data; }
   size_t   data_size() const { return _data.size(); }

   bool operator == ( const pq_public_key_type& o ) const { return _tag == o._tag && _data == o._data; }
   bool operator != ( const pq_public_key_type& o ) const { return _tag != o._tag || _data != o._data; }
   bool operator <  ( const pq_public_key_type& o ) const { return std::tie(_tag, _data) < std::tie(o._tag, o._data); }

   std::string to_string() const;
   static pq_public_key_type from_string( const std::string& s );
};

// pack/unpack/pack_size for pq_public_key_type (exact-size, no length prefix)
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
         case 0: data_size = fc::mldsa87_public_key::data_size(); break;
         case 1: data_size = 1952; break;  // ML-DSA-65 (reserved)
         case 2: data_size = v.data().empty() ? 32 : v.data().size(); break;  // SLH-DSA variable
         case 3: data_size = 32; break;  // SHA-256 key commitment
         default: FC_THROW_EXCEPTION( fc::exception, "unsupported_pq_algorithm" );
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
