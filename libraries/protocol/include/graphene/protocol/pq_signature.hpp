#pragma once
#include <fc/crypto/sha256.hpp>
#include <fc/io/raw.hpp>
#include <fc/exception/exception.hpp>
#include <cstdint>
#include <vector>
#include <string>
#include <array>

namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// pq_signature_type: post-quantum signature envelope.
//   _tag:    0 = ML-DSA-87, 1 = ML-DSA-65(reserved), 2 = SLH-DSA, 3 = Hybrid
//   _key_ref: SHA-256 of the authority public key that verifies this signature
//   _sig:    exact-size signature bytes (4627 for tag 0, 3309 for tag 1, per
//            parameter set for tag 2, 4692 for tag 3 hybrid)
// pack writes: tag(1) || key_ref(32) || sig(N) with no length prefix.
//------------------------------------------------------------------------------
struct pq_signature_type
{
   uint8_t  _tag = 0;   // 0=ML-DSA-87, 1=ML-DSA-65(reserved), 2=SLH-DSA, 3=Hybrid
   ::fc::sha256 _key_ref;
   std::vector<char> _sig;

   pq_signature_type() : _tag(0) {}
   pq_signature_type( uint8_t tag, const ::fc::sha256& key_ref, const std::vector<char>& sig )
      : _tag(tag), _key_ref(key_ref), _sig(sig) {}

   uint8_t  which() const { return _tag; }
   const ::fc::sha256& key_ref() const { return _key_ref; }
   const std::vector<char>& sig() const { return _sig; }

   bool operator == ( const pq_signature_type& o ) const
   { return _tag == o._tag && _key_ref == o._key_ref && _sig == o._sig; }
   bool operator != ( const pq_signature_type& o ) const { return !(*this == o); }
   bool operator <  ( const pq_signature_type& o ) const
   { return std::tie(_tag, _key_ref, _sig) < std::tie(o._tag, o._key_ref, o._sig); }
};

} } // graphene::protocol

// pack/unpack/pack_size for pq_signature_type (exact-size, no length prefix)
// Placed at file scope (outside graphene::protocol) so that fc::* name lookup
// inside fc::raw resolves to the global fc namespace correctly.
namespace fc { namespace raw {

   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::pq_signature_type& v,
                     uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      uint8_t tag = v.which();
      s.write( (const char*)&tag, 1 );
      s.write( (const char*)v.key_ref().data(), 32 );
      s.write( v.sig().data(), v.sig().size() );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::protocol::pq_signature_type& v,
                       uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      uint8_t tag = 0;
      s.read( (char*)&tag, 1 );
      std::array<char, 32> key_ref_bytes;
      s.read( key_ref_bytes.data(), 32 );
      ::fc::sha256 key_ref;
      memcpy( key_ref.data(), key_ref_bytes.data(), 32 );

      uint32_t sig_size = 0;
      switch ( tag ) {
         case 0: sig_size = 4627; break;  // ML-DSA-87
         case 1: sig_size = 3309; break;  // ML-DSA-65 (reserved)
         case 2: sig_size = 7856; break;  // SLH-DSA 128s
         case 3: sig_size = 4692; break;  // Hybrid
         default: FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
      }
      FC_ASSERT( s.remaining() >= sig_size, "insufficient bytes for pq_signature_type" );
      std::vector<char> sig( sig_size );
      s.read( sig.data(), sig_size );
      v = graphene::protocol::pq_signature_type( tag, key_ref, sig );
   }

   inline size_t pack_size( const graphene::protocol::pq_signature_type& v )
   {
      return 1 + 32 + v.sig().size();
   }

}} // namespace fc::raw

FC_REFLECT( graphene::protocol::pq_signature_type, (_tag)(_key_ref)(_sig) )
