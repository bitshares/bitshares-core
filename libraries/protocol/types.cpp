#include <graphene/protocol/types.hpp>
#include <graphene/protocol/fee_schedule.hpp>

#include <fc/crypto/base58.hpp>
#include <fc/crypto/ripemd160.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/raw.hpp>
#include <fc/variant.hpp>

namespace graphene { namespace protocol {

    public_key_type::public_key_type( const fc::ecc::public_key& pubkey )
        :_key( pubkey.serialize() ) {};

    public_key_type::public_key_type( const std::string& base58str )
    {
       // TODO:  Refactor syntactic checks into static is_valid()
       //        to make public_key_type API more similar to address API
       std::string prefix( GRAPHENE_ADDRESS_PREFIX );
       const size_t prefix_len = prefix.size();
       FC_ASSERT( base58str.size() > prefix_len );
       FC_ASSERT( base58str.substr( 0, prefix_len ) ==  prefix , "", ("base58str", base58str) );
       auto bin = fc::from_base58( base58str.substr( prefix_len ) );
       // Unpack binary_key: [check (4 bytes)][data (33 bytes)]
       FC_ASSERT( bin.size() >= 37, "Invalid public key data length" );
       fc::ecc::public_key_data data;
       memcpy( data.data(), bin.data() + 4, 33 );
       uint32_t check = 0;
       memcpy( &check, bin.data(), 4 );
       FC_ASSERT( fc::ripemd160::hash( (char*) data.data(), data.size() )._hash[0].value() == check );
        _key = data;
    };

    public_key_type::operator std::string() const
    {
       std::vector<char> data( _key.begin(), _key.end() );
       return GRAPHENE_ADDRESS_PREFIX + fc::to_base58( data );
    }

} } // graphene::protocol

namespace fc {

void from_variant( const fc::variant& var,
                   std::shared_ptr<const graphene::protocol::fee_schedule>& vo,
                   uint32_t max_depth )
{
   if( var.is_null() )
   {
      vo = nullptr;
   }
   else
   {
      FC_ASSERT( max_depth > 0, "Recursion depth exceeded!" );
      auto fs = std::make_shared< graphene::protocol::fee_schedule >();
      from_variant( var, *fs, max_depth - 1 );
      vo = fs;
   }
}

} // fc
