#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/base58.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/exception/exception.hpp>
#include <fc/string.hpp>

namespace graphene { namespace protocol {

std::string pq_public_key_type::to_string() const
{
   // Pack binary: [tag (1 byte)][data (variable)]
   std::vector<char> buf;
   buf.push_back( _tag );
   buf.insert( buf.end(), _data.begin(), _data.end() );
   // Append SHA-384-truncated checksum
   fc::sha384 h = fc::sha384::hash( buf.data(), buf.size() );
   buf.insert( buf.end(), h.data(), h.data() + 4 );
   return "BTSMLD" + fc::to_base58( buf );
}

pq_public_key_type pq_public_key_type::from_string( const std::string& s )
{
   // Verify base58 prefix
   const std::string prefix = "BTSMLD";
   FC_ASSERT( s.size() > prefix.size(), "Invalid PQ public key: missing prefix" );
   FC_ASSERT( s.substr( 0, prefix.size() ) == prefix, "Invalid PQ public key prefix" );

   std::vector<char> bin = fc::from_base58( s.substr( prefix.size() ) );
   // Unpack binary: [tag (1 byte)][data (variable)][checksum (4 bytes)]
   FC_ASSERT( bin.size() >= 5, "Invalid PQ public key: too short" );

   uint8_t tag = bin[0];
   // Validate tag per Spec Appendix F.3: tag 1 (ML-DSA-65) is reserved,
   // tags > 3 are unsupported.
   FC_ASSERT( tag != 1, "PQ public key tag 1 (ML-DSA-65) is reserved" );
   FC_ASSERT( tag <= 3, "PQ public key tag ${t} is not supported", ("t", tag) );
   std::vector<char> data( bin.begin() + 1, bin.end() - 4 );  // exclude tag and checksum
   
   // Verify checksum
   std::vector<char> to_hash( bin.begin(), bin.end() - 4 );
   fc::sha384 h = fc::sha384::hash( to_hash.data(), to_hash.size() );
   std::vector<char> expected_checksum( h.data(), h.data() + 4 );
   FC_ASSERT( std::equal( bin.end() - 4, bin.end(), expected_checksum.begin() ), "Invalid PQ public key checksum" );

   return pq_public_key_type( tag, data );
}

fc::sha256 pq_public_key_type::key_id() const
{
   // Spec F.1: key_id = SHA-256(tag || data)
   std::vector<char> buf;
   buf.push_back( static_cast<char>( _tag ) );
   buf.insert( buf.end(), _data.begin(), _data.end() );
   return fc::sha256::hash( buf.data(), buf.size() );
}

} } // graphene::protocol
