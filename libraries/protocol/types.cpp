#include <graphene/protocol/types.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/address.hpp>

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
       // Unpack binary_key: [data (33 bytes)][check (4 bytes)] - checksum LAST
       FC_ASSERT( bin.size() == 37, "Invalid public key data length" );
       fc::ecc::public_key_data data;
       memcpy( data.data(), bin.data(), 33 );
       uint32_t check = 0;
       memcpy( &check, bin.data() + 33, 4 );
       fc::ripemd160 computed_check = fc::ripemd160::hash(
           std::string( (char*) data.data(), data.size() ) );
       FC_ASSERT( computed_check._hash[0].value() == check, "Invalid public key checksum" );
        _key = data;
    };

    public_key_type::operator std::string() const
    {
       // Format: [data(33)][check(4)] where check = first 4 bytes of RIPEMD160(data)
       char bin_key[37];
       memcpy( bin_key, _key.data(), 33 );
       auto checksum = fc::ripemd160::hash( (char*)_key.data(), 33 );
       memcpy( bin_key + 33, (char*)&checksum._hash[0], 4 );
       return GRAPHENE_ADDRESS_PREFIX + fc::to_base58( bin_key, sizeof(bin_key) );
    }

    // Static validation helper
    bool public_key_type::is_valid( const std::string& base58str, const std::string& prefix )
    {
        const size_t prefix_len = prefix.size();
        if( base58str.size() <= prefix_len )
            return false;
        if( base58str.substr( 0, prefix_len ) != prefix )
            return false;
        std::vector<char> v;
        try
        {
            v = fc::from_base58( base58str.substr( prefix_len ) );
        }
        catch( const fc::parse_error_exception& e )
        {
            return false;
        }
        if( v.size() != 37 )
            return false;
        fc::ecc::public_key_data data;
        memcpy( data.data(), v.data(), 33 );
        uint32_t check = 0;
        memcpy( &check, v.data() + 33, 4 );
        fc::ripemd160 computed_check = fc::ripemd160::hash(
            std::string( (char*) data.data(), data.size() ) );
        return computed_check._hash[0].value() == check;
    }

    // WIRE-6: order public keys by address (ripemd160(sha512(key))), not by raw
    // key bytes, so wire order matches upstream graphene and historical
    // transaction/digest ids are preserved.
    bool operator < ( const public_key_type& p1, const public_key_type& p2 )
    {
       return address( p1 ) < address( p2 );
    }

} } // graphene::protocol

namespace fc {

// to_variant/from_variant for graphene::protocol::public_key_type
// JSON serialization uses base58 string format (BTS + base58(data + checksum))
void to_variant( const graphene::protocol::public_key_type& var, variant& vo, uint32_t max_depth )
{
    vo = std::string(var);
}

void from_variant( const variant& var, graphene::protocol::public_key_type& vo, uint32_t max_depth )
{
    vo = graphene::protocol::public_key_type( var.as_string() );
}

// from_variant for shared_ptr<const fee_schedule>: allocate on first use, then
// delegate to the non-const fee_schedule overload. Do not decrement max_depth
// because the nested object is deserialized by the delegated call.
void from_variant( const fc::variant& var, std::shared_ptr<const graphene::protocol::fee_schedule>& vo,
                   uint32_t max_depth ) {
    if( !vo ) vo = std::make_shared<const graphene::protocol::fee_schedule>();
    from_variant( var, const_cast<graphene::protocol::fee_schedule&>(*vo), max_depth );
}

} // fc
