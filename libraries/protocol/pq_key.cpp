#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/base58.hpp>
#include <fc/crypto/hex.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/exception/exception.hpp>
#include <fc/string.hpp>

namespace graphene { namespace protocol {

namespace {

// BSIP-137 S-1: one base58 prefix per pq_public_key_type tag. Longer prefixes
// are matched first so BTSMLD65 wins over BTSMLD.
struct pq_key_prefix_entry
{
   const char* prefix;
   uint8_t     tag;
};

const pq_key_prefix_entry PQ_KEY_PREFIXES[] = {
   { "BTSMLD65", 1 },
   { "BTSMLD",   0 },
   { "BTSLHS",   2 },
   { "BTSCOM",   3 },
};

const char* pq_key_prefix_for_tag( uint8_t tag )
{
   for( const auto& entry : PQ_KEY_PREFIXES )
      if( entry.tag == tag )
         return entry.prefix;
   return nullptr;
}

/// Exact payload size for a tag. SLH-DSA includes the parameter-set byte.
size_t pq_key_exact_size( uint8_t tag, const std::vector<char>& data )
{
   switch( tag )
   {
      case 0: return ::fc::ML_DSA_87_PUBLIC_KEY_SIZE;
      case 1: FC_THROW_EXCEPTION( ::fc::exception, "reserved_pq_algorithm: tag 1 ML-DSA-65 not yet implemented" );  // ML-DSA-65, reserved
      case 2:
      {
         // I4 / BSIP-137: 0x03 = SLH-DSA-128s (32-byte key), 0x07 = SLH-DSA-256s
         // (64-byte key), matching the wire codec in pq_key.hpp and FIPS 205.
         FC_ASSERT( !data.empty(), "SLH-DSA public key is missing its parameter-set byte" );
         if( static_cast<uint8_t>( data[0] ) == 0x03 )
            return 1 + ::fc::SLH_DSA_128S_PUBLIC_KEY_SIZE;
         if( static_cast<uint8_t>( data[0] ) == 0x07 )
            return 1 + ::fc::SLH_DSA_256S_PUBLIC_KEY_SIZE;
         FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
      }
      case 3: return 32;
      default: FC_THROW_EXCEPTION( ::fc::exception, "unsupported_pq_algorithm" );
   }
}

} // namespace

std::string pq_public_key_type::to_string() const
{
   const char* prefix = pq_key_prefix_for_tag( _tag );
   FC_ASSERT( prefix != nullptr, "unsupported_pq_algorithm: tag ${t} has no base58 prefix", ("t", _tag) );
   FC_ASSERT( _data.size() == pq_key_exact_size( _tag, _data ),
              "pq_public_key_type tag ${t} expects ${n} bytes, got ${a}",
              ("t", _tag)("n", pq_key_exact_size( _tag, _data ))("a", _data.size()) );

   // Pack binary: [tag (1 byte)][data (exact size)], then a SHA-384-truncated checksum.
   std::vector<char> buf;
   buf.reserve( 1 + _data.size() + 4 );
   buf.push_back( static_cast<char>( _tag ) );
   buf.insert( buf.end(), _data.begin(), _data.end() );
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   buf.insert( buf.end(), h.data(), h.data() + 4 );
   return std::string( prefix ) + fc::to_base58( buf );
}

pq_public_key_type pq_public_key_type::from_string( const std::string& s )
{
   // Match the longest prefix first: BTSMLD65 before BTSMLD.
   const pq_key_prefix_entry* matched = nullptr;
   size_t prefix_len = 0;
   for( const auto& entry : PQ_KEY_PREFIXES )
   {
      size_t len = std::strlen( entry.prefix );
      if( len > prefix_len && s.size() > len && s.compare( 0, len, entry.prefix ) == 0 )
      {
         matched = &entry;
         prefix_len = len;
      }
   }
   FC_ASSERT( matched != nullptr, "Invalid PQ public key: unknown base58 prefix" );

   std::vector<char> bin = fc::from_base58( s.substr( prefix_len ) );
   FC_ASSERT( bin.size() >= 5, "Invalid PQ public key: too short" );

   uint8_t tag = static_cast<uint8_t>( bin[0] );
   FC_ASSERT( tag == matched->tag,
              "PQ public key prefix ${p} does not match tag ${t}",
              ("p", matched->prefix)("t", (int)tag) );

   // Verify the checksum before allocating or trusting the payload.
   std::vector<char> to_hash( bin.begin(), bin.end() - 4 );
   fc::sha384 h = fc::sha384::hash( to_hash.data(), to_hash.size() );
   std::vector<char> expected_checksum( h.data(), h.data() + 4 );
   FC_ASSERT( std::equal( bin.end() - 4, bin.end(), expected_checksum.begin() ),
              "Invalid PQ public key checksum" );

   std::vector<char> data( bin.begin() + 1, bin.end() - 4 );
   FC_ASSERT( data.size() == pq_key_exact_size( tag, data ),
              "pq_public_key_type tag ${t} expects ${n} bytes, got ${a}",
              ("t", (int)tag)("n", pq_key_exact_size( tag, data ))("a", data.size()) );

   return pq_public_key_type( tag, data );
}

fc::sha256 pq_public_key_type::key_id() const
{
   // Spec F.1 / BSIP-151 / PV-09: key_id = SHA-384(tag || data)[:32]
   std::vector<char> buf;
   buf.push_back( static_cast<char>( _tag ) );
   buf.insert( buf.end(), _data.begin(), _data.end() );
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   return fc::sha256( h.data(), 32 );
}

// pq_kem_key_type key_id(): SHA-384(tag || data)[:32] (BSIP-151 / CNSA 2.0, aligned with pq_public_key_type)
fc::sha256 pq_kem_key_type::key_id() const
{
   std::vector<char> buf;
   buf.push_back( static_cast<char>( _tag ) );
   buf.insert( buf.end(), _data.begin(), _data.end() );
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   return fc::sha256( h.data(), 32 );
}

// to_string() with BTSKEM prefix and SHA-384 checksum
std::string pq_kem_key_type::to_string() const
{
   const char* prefix = "BTSKEM";
   FC_ASSERT( _data.size() == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
              "pq_kem_key_type: ML-KEM-1024 EK must be 1568 bytes" );

   // Pack binary: [tag (1 byte)][data (exact size)], then a SHA-384-truncated checksum.
   std::vector<char> buf;
   buf.reserve( 1 + _data.size() + 4 );
   buf.push_back( static_cast<char>( _tag ) );
   buf.insert( buf.end(), _data.begin(), _data.end() );
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   buf.insert( buf.end(), h.data(), h.data() + 4 );
   return std::string( prefix ) + fc::to_base58( buf );
}

pq_kem_key_type pq_kem_key_type::from_string( const std::string& s )
{
   const char* prefix = "BTSKEM";
   FC_ASSERT( s.size() > std::strlen( prefix ) && s.compare( 0, std::strlen( prefix ), prefix ) == 0,
              "Invalid PQ KEM key: expected BTSKEM prefix" );

   std::vector<char> bin = fc::from_base58( s.substr( std::strlen( prefix ) ) );
   FC_ASSERT( bin.size() >= 1 + 4, "Invalid PQ KEM key: too short" );

   uint8_t tag = static_cast<uint8_t>( bin[0] );
   FC_ASSERT( tag == 0,
              "pq_kem_key_type: only tag 0 (ML-KEM-1024 EK) is supported, got tag ${t}", ("t", tag) );

   // Verify the checksum before allocating or trusting the payload.
   std::vector<char> to_hash( bin.begin(), bin.end() - 4 );
   fc::sha384 h = fc::sha384::hash( to_hash.data(), to_hash.size() );
   std::vector<char> expected_checksum( h.data(), h.data() + 4 );
   FC_ASSERT( std::equal( bin.end() - 4, bin.end(), expected_checksum.begin() ),
              "Invalid PQ KEM key checksum" );

   std::vector<char> data( bin.begin() + 1, bin.end() - 4 );
   FC_ASSERT( data.size() == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
              "pq_kem_key_type tag 0 expects ${n} bytes, got ${a}",
              ("n", fc::ML_KEM_1024_ENCAP_KEY_SIZE)("a", data.size()) );

   return pq_kem_key_type( data );
}

bool pq_key_hash_type::is_null() const
{
   for( unsigned char c : data )
      if( c != 0 ) return false;
   return true;
}

bool pq_key_hash_type::operator==( const pq_key_hash_type& other ) const
{
   return data == other.data;
}

bool pq_key_hash_type::operator!=( const pq_key_hash_type& other ) const
{
   return !(*this == other);
}

bool pq_key_hash_type::operator<( const pq_key_hash_type& other ) const
{
   return data < other.data;
}

// pq_key_hash_raw(): core-local SHA-384([tag][data])[:20]
//   (BSIP-137 / BTS-KA-1 §4.1, R4.1.1-R4.1.3). The pinned fc submodule does not
//   yet provide fc::pq_key_hash_raw(), so graphene::protocol defines its own,
//   mirroring the fc convention: input is the canonical serialization [tag][data],
//   output is the first 20 bytes of the SHA-384 digest. Empty input is rejected.
pq_key_hash_type pq_key_hash_raw( uint8_t tag, const std::vector<char>& data )
{
   FC_ASSERT( !data.empty(), "pq_key_hash_raw: cannot hash empty key data" );

   std::vector<char> buf;
   buf.reserve( 1 + data.size() );
   buf.push_back( static_cast<char>( tag ) );
   buf.insert( buf.end(), data.begin(), data.end() );
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   pq_key_hash_type result;
   for( size_t i = 0; i < result.data.size(); ++i )
      result.data[i] = static_cast<unsigned char>( h.data()[i] );
   return result;
}

void to_variant( const pq_key_hash_type& var, fc::variant& vo, uint32_t max_depth )
{
   vo = fc::to_hex( (const char*)var.data.data(), static_cast<uint32_t>( var.data.size() ) );
}

void from_variant( const fc::variant& var, pq_key_hash_type& vo, uint32_t max_depth )
{
   std::string hex = var.as_string();
   size_t n = fc::from_hex( hex, (char*)vo.data.data(), vo.data.size() );
   FC_ASSERT( n == vo.data.size(), "invalid pq_key_hash_type hex string" );
}

} } // graphene::protocol
