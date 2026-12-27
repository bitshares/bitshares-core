#pragma once
#include <fc/crypto/sha256.hpp>
#include <fc/io/raw.hpp>
#include <fc/exception/exception.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/slhdsa.hpp>
#include <fc/crypto/pq_types.hpp>
#include <cstdint>
#include <vector>
#include <string>
#include <array>

namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// pq_signature_type: post-quantum signature envelope.
//   _tag:    0 = ML-DSA-87, 1 = ML-DSA-65(reserved), 2 = SLH-DSA, 3 = Hybrid
//   _key_ref: SHA-256 of the authority public key that verifies this signature
//   _sig:    exact-size signature bytes (4627 for tag 0, 3309 for tag 1,
//            parameter-set byte || signature for tag 2, 4692 for tag 3 hybrid)
//            tag 2 wire format: parameter-set byte (1) || signature bytes;
//            0x03 = SHA-256-128s (total 7856 B), 0x07 = SHA-256-256s (total 29792 B)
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

   // Tag 0xFF marks an absent signature. A block header always carries the
   // gated field under the current format, so the empty state needs a
   // well-defined encoding instead of a zero-length tag-0 signature, which the
   // exact-size decoder must reject. The wire value is tag(1) || key_ref(32)
   // and no signature bytes.
   constexpr uint8_t PQ_SIGNATURE_ABSENT_TAG = 0xFF;

   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::pq_signature_type& v,
                     uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      uint8_t tag = v.sig().empty() ? PQ_SIGNATURE_ABSENT_TAG : v.which();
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

      if ( tag == PQ_SIGNATURE_ABSENT_TAG ) {
         v = graphene::protocol::pq_signature_type( PQ_SIGNATURE_ABSENT_TAG, key_ref, {} );
         return;
      }

      // Signature sizes are pinned to the fc codec constants (fc/crypto/mldsa.hpp,
      // slhdsa.hpp, pq_types.hpp) per GOV-14. Do not duplicate them as literals;
      // any change to the fc constant propagates here automatically.
      uint32_t sig_size = 0;
      switch ( tag ) {
         case 0: sig_size = fc::ML_DSA_87_SIGNATURE_SIZE; break;  // ML-DSA-87
         case 1: FC_THROW_EXCEPTION( ::fc::exception, "reserved_pq_algorithm: tag 1 ML-DSA-65 not yet implemented" );  // ML-DSA-65 (reserved)
         case 2: {
            // SLH-DSA wire format: parameter-set byte (1) || signature bytes.
            // _sig[0] is the parameter set; it selects the exact total size.
            // 0x03 = SHA-256-128s (total fc::SLH_DSA_128S_SIGNATURE_SIZE B),
            // 0x07 = SHA-256-256s (total fc::SLH_DSA_256S_SIGNATURE_SIZE B).
            if ( s.remaining() < 1 )
               FC_THROW_EXCEPTION( ::fc::exception, "insufficient bytes for slhdsa parameter set" );
            char param_byte = 0;
            s.read( &param_byte, 1 );
            switch ( static_cast<unsigned char>( param_byte ) ) {
               case 0x03: sig_size = fc::SLH_DSA_128S_SIGNATURE_SIZE; break;  // SLH-DSA 128s
               case 0x07: sig_size = fc::SLH_DSA_256S_SIGNATURE_SIZE; break; // SLH-DSA 256s
               default: FC_THROW_EXCEPTION( ::fc::exception, "unsupported_slhdsa_parameter_set" );
            }
            FC_ASSERT( s.remaining() >= sig_size - 1,
                       "insufficient bytes for slhdsa signature" );
            // parameter-set byte already consumed; it is _sig[0], read the rest
            std::vector<char> sig( sig_size );
            sig[0] = param_byte;
            s.read( sig.data() + 1, sig_size - 1 );
            v = graphene::protocol::pq_signature_type( tag, key_ref, sig );
            return;
         }
         case 3: sig_size = fc::HYBRID_SIGNATURE_SIZE; break;  // Hybrid
         default: FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
      }
      FC_ASSERT( s.remaining() >= sig_size, "insufficient bytes for pq_signature_type" );
      std::vector<char> sig( sig_size );
      s.read( sig.data(), sig_size );
      v = graphene::protocol::pq_signature_type( tag, key_ref, sig );
   }

   // Route the reflected-dispatch path back to the exact-size codec so nested
   // signatures (transactions, blocks, vectors) do not gain a vector length
   // prefix (BSIP-137: tag || key_ref(32) || sig, no length prefix).
   namespace detail {
      template<>
      struct if_enum<graphene::protocol::pq_signature_type, void>
      {
         template<typename Stream>
         static void pack( Stream& s, const graphene::protocol::pq_signature_type& v, uint32_t _max_depth )
         {
            fc::raw::pack( s, v, _max_depth );
         }
         template<typename Stream>
         static void unpack( Stream& s, graphene::protocol::pq_signature_type& v, uint32_t _max_depth )
         {
            fc::raw::unpack( s, v, _max_depth );
         }
      };
   }

   inline size_t pack_size( const graphene::protocol::pq_signature_type& v )
   {
      return 1 + 32 + v.sig().size();
   }

}} // namespace fc::raw

FC_REFLECT( graphene::protocol::pq_signature_type, (_tag)(_key_ref)(_sig) )
