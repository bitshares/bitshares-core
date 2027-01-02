#pragma once
#include <graphene/protocol/types.hpp>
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
      uint8_t pset = 0;
      bool pset_prefix = false;
      switch ( tag ) {
         case 0: data_size = ::fc::ML_DSA_87_PUBLIC_KEY_SIZE; break;
         case 1: FC_THROW_EXCEPTION( ::fc::exception, "reserved_pq_algorithm: tag 1 ML-DSA-65 not yet implemented" );  // ML-DSA-65 (reserved)
         case 2:
            // SLH-DSA: first byte of data is the parameter-set byte
            //   0x03 = SLH-DSA-128s (32-byte key), 0x07 = SLH-DSA-256s (64-byte key)
            // Matches fc::raw codec for fc::slhdsa_public_key in pq_codec.hpp
            // and JS/Python SDKs (0x03=128s, 0x07=256s per FIPS 205).
            s.read( (char*)&pset, 1 );
            if ( pset == 0x03 )
               data_size = 1 + fc::SLH_DSA_128S_PUBLIC_KEY_SIZE;   // 33 = [pset][32-byte key]
            else if ( pset == 0x07 )
               data_size = 1 + fc::SLH_DSA_256S_PUBLIC_KEY_SIZE;   // 65 = [pset][64-byte key]
            else
               FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
            pset_prefix = true;
            break;
         case 3: data_size = 32; break;  // SHA-256 key commitment
         case 4: FC_THROW_EXCEPTION( ::fc::exception, "reserved_pq_algorithm: tag 4 HQC not yet implemented" );  // HQC (FIPS 207) - crypto-agility reserve
         case 5: FC_THROW_EXCEPTION( ::fc::exception, "reserved_pq_algorithm: tag 5 FN-DSA not yet implemented" );  // FN-DSA (FIPS 206) - crypto-agility reserve
         default: FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
      }
      FC_ASSERT( s.remaining() >= data_size - (pset_prefix ? 1u : 0u),
                 "insufficient bytes for pq_public_key_type" );
      std::vector<char> data( data_size );
      size_t offset = 0;
      if ( pset_prefix )
         data[offset++] = static_cast<char>( pset );
      s.read( data.data() + offset, data_size - offset );
      v = graphene::protocol::pq_public_key_type( tag, data );
   }

   // The generic fc::raw pack template dispatches reflected types through
   // detail::if_reflected -> detail::if_enum, which would apply the reflected
   // member layout (tag byte plus a length-prefixed vector<char>) instead of
   // the exact-size wire format. Route nested pack/unpack back to the
   // exact-size codec above so a pq_public_key_type inside a map, pair or
   // static_variant serializes identically to a top-level key (BSIP-137).
   namespace detail {
      template<>
      struct if_enum<graphene::protocol::pq_public_key_type, void>
      {
         template<typename Stream>
         static void pack( Stream& s, const graphene::protocol::pq_public_key_type& v, uint32_t _max_depth )
         {
            fc::raw::pack( s, v, _max_depth );
         }
         template<typename Stream>
         static void unpack( Stream& s, graphene::protocol::pq_public_key_type& v, uint32_t _max_depth )
         {
            fc::raw::unpack( s, v, _max_depth );
         }
      };
   }

   inline size_t pack_size( const graphene::protocol::pq_public_key_type& v )
   {
      return 1 + v.data().size();
   }
}} // namespace fc::raw

// pack/unpack/pack_size for pq_kem_key_type (exact-size, no length prefix)
// Tag 0 = ML-KEM-1024 encapsulation key (1568 bytes)
namespace fc { namespace raw {
   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::pq_kem_key_type& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      FC_ASSERT( v.data().size() == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
                 "pq_kem_key_type: ML-KEM-1024 EK must be 1568 bytes" );
      uint8_t tag = v.which(); // always 0 for ML-KEM-1024
      s.write( (const char*)&tag, 1 );
      s.write( v.data().data(), v.data().size() );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::protocol::pq_kem_key_type& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      uint8_t tag = 0;
      s.read( (char*)&tag, 1 );
      FC_ASSERT( tag == 0, "pq_kem_key_type: only tag 0 (ML-KEM-1024 EK) is supported" );
      constexpr size_t DATA_SIZE = fc::ML_KEM_1024_ENCAP_KEY_SIZE; // 1568
      FC_ASSERT( s.remaining() >= DATA_SIZE, "insufficient bytes for pq_kem_key_type" );
      std::vector<char> data( DATA_SIZE );
      s.read( data.data(), DATA_SIZE );
      v = graphene::protocol::pq_kem_key_type( data );
   }

   // The generic fc::raw pack template dispatches reflected types through
   // detail::if_reflected -> detail::if_enum. Route nested pack/unpack back to
   // the exact-size codec above so a pq_kem_key_type inside a map, pair or
   // static_variant serializes identically to a top-level key.
   namespace detail {
      template<>
      struct if_enum<graphene::protocol::pq_kem_key_type, void>
      {
         template<typename Stream>
         static void pack( Stream& s, const graphene::protocol::pq_kem_key_type& v, uint32_t _max_depth )
         {
            fc::raw::pack( s, v, _max_depth );
         }
         template<typename Stream>
         static void unpack( Stream& s, graphene::protocol::pq_kem_key_type& v, uint32_t _max_depth )
         {
            fc::raw::unpack( s, v, _max_depth );
         }
      };
   }

   inline size_t pack_size( const graphene::protocol::pq_kem_key_type& v )
   {
      return 1 + v.data().size();
   }
}} // namespace fc::raw

//------------------------------------------------------------------------------
// pq_key_hash_type: 20-byte truncated SHA-384 of canonical PQ key serialization
//   [tag][data] (BSIP-137 / BTS-KA-1 §4.1, R4.1.1-R4.1.3).
//   Core-local definition: the pinned fc submodule does not yet provide
//   fc::pq_key_hash_type or fc::pq_key_hash_raw(), so graphene::protocol defines
//   its own. Do not #include <fc/crypto/pq_key_hash.hpp> or call
//   fc::pq_key_hash_raw().
//------------------------------------------------------------------------------
namespace graphene { namespace protocol {

struct pq_key_hash_type
{
   std::array<unsigned char, 20> data{};

   bool is_null() const;
   bool operator==( const pq_key_hash_type& other ) const;
   bool operator!=( const pq_key_hash_type& other ) const;
   bool operator<( const pq_key_hash_type& other ) const;
};

} } // graphene::protocol

namespace std {
   template<>
   struct hash<graphene::protocol::pq_key_hash_type>
   {
      size_t operator()( const graphene::protocol::pq_key_hash_type& h ) const noexcept
      {
         size_t result = 0;
         for( unsigned char c : h.data )
            result = result * 31u + static_cast<size_t>( c );
         return result;
      }
   };
}

// pack/unpack/pack_size for pq_key_hash_type (exact-size 20 bytes, no length prefix)
namespace fc { namespace raw {

   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::pq_key_hash_type& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      s.write( (const char*)v.data.data(), v.data.size() );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::protocol::pq_key_hash_type& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      FC_ASSERT( s.remaining() >= v.data.size(), "insufficient bytes for pq_key_hash_type" );
      s.read( (char*)v.data.data(), v.data.size() );
   }

   // Route nested pack/unpack back to the exact-size codec above so a
   // pq_key_hash_type inside a map, pair or static_variant serializes
   // identically to a top-level value (BSIP-137).
   namespace detail {
      template<>
      struct if_enum<graphene::protocol::pq_key_hash_type, void>
      {
         template<typename Stream>
         static void pack( Stream& s, const graphene::protocol::pq_key_hash_type& v, uint32_t _max_depth )
         {
            fc::raw::pack( s, v, _max_depth );
         }
         template<typename Stream>
         static void unpack( Stream& s, graphene::protocol::pq_key_hash_type& v, uint32_t _max_depth )
         {
            fc::raw::unpack( s, v, _max_depth );
         }
      };
   }

   inline size_t pack_size( const graphene::protocol::pq_key_hash_type& v )
   {
      return v.data.size();
   }

   // Route nested pack/unpack for pq_key_hash_type through the exact-size
   // codec (20 bytes, no length prefix) instead of reflection.
   namespace detail {
      template<>
      struct if_class<graphene::protocol::pq_key_hash_type, void>
      {
         template<typename Stream>
         static void pack( Stream& s, const graphene::protocol::pq_key_hash_type& v, uint32_t _max_depth )
         {
            fc::raw::pack( s, v, _max_depth );
         }
         template<typename Stream>
         static void unpack( Stream& s, graphene::protocol::pq_key_hash_type& v, uint32_t _max_depth )
         {
            fc::raw::unpack( s, v, _max_depth );
         }
      };
   }

}} // namespace fc::raw

namespace graphene { namespace protocol {

// JSON form: hex string of the 20 bytes
void to_variant( const pq_key_hash_type& var, fc::variant& vo, uint32_t max_depth = 1 );
void from_variant( const fc::variant& var, pq_key_hash_type& vo, uint32_t max_depth = 1 );

// Core-local hash: SHA-384([tag][data])[:20]. The pinned fc submodule does not
// yet provide fc::pq_key_hash_raw(), so graphene::protocol defines its own.
pq_key_hash_type pq_key_hash_raw( uint8_t tag, const std::vector<char>& data );

} } // graphene::protocol

FC_REFLECT_TYPENAME( graphene::protocol::pq_key_hash_type )