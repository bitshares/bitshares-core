/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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

#include <memory>
#include <vector>
#include <deque>
#include <cstdint>
#include <array>
#include <string>

#include <boost/preprocessor/seq/for_each.hpp>
#include <boost/preprocessor/seq/transform.hpp>
#include <boost/preprocessor/seq/elem.hpp>
#include <boost/preprocessor/seq/enum.hpp>
#include <boost/preprocessor/tuple/elem.hpp>
#include <boost/preprocessor/cat.hpp>

#include <boost/rational.hpp>

#include <fc/container/flat_fwd.hpp>
#include <fc/io/varint.hpp>
#include <fc/io/enum_type.hpp>
#include <fc/crypto/ripemd160.hpp>
#include <fc/crypto/sha1.hpp>
#include <fc/crypto/sha224.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/hash160.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/slhdsa.hpp>
#include <fc/crypto/pq_types.hpp>
#include <fc/reflect/reflect.hpp>
#include <fc/reflect/variant.hpp>
#include <fc/optional.hpp>
#include <fc/safe.hpp>
#include <fc/container/flat.hpp>
#include <fc/string.hpp>

#include <fc/io/datastream.hpp>
#include <fc/io/raw_fwd.hpp>
#include <fc/static_variant.hpp>

#include <graphene/protocol/object_id.hpp>
#include <graphene/protocol/config.hpp>

#define GRAPHENE_EXTERNAL_SERIALIZATION_VARIANT(ext, type) \
namespace fc { \
   ext template void from_variant( const variant& v, type& vo, uint32_t max_depth ); \
   ext template void to_variant( const type& v, variant& vo, uint32_t max_depth ); \
}

#define GRAPHENE_EXTERNAL_SERIALIZATION_PACK(ext, type) \
namespace fc { namespace raw { \
   ext template void pack< datastream<size_t>, type >( \
         datastream<size_t>& s, const type& tx, uint32_t _max_depth ); \
   ext template void pack< sha256::encoder, type >( \
         sha256::encoder& s, const type& tx, uint32_t _max_depth ); \
   ext template void pack< datastream<char*>, type >( \
         datastream<char*>& s, const type& tx, uint32_t _max_depth ); \
   ext template void unpack< datastream<const char*>, type >( \
         datastream<const char*>& s, type& tx, uint32_t _max_depth ); \
} }

#define GRAPHENE_EXTERNAL_SERIALIZATION(ext, type) \
   GRAPHENE_EXTERNAL_SERIALIZATION_VARIANT(ext, type) \
   GRAPHENE_EXTERNAL_SERIALIZATION_PACK(ext, type)

#define GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION(type) GRAPHENE_EXTERNAL_SERIALIZATION(extern, type)
#define GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION(type) GRAPHENE_EXTERNAL_SERIALIZATION(/*not extern*/, type)

#define GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION_VARIANT(type) \
   GRAPHENE_EXTERNAL_SERIALIZATION_VARIANT(/*not extern*/, type)
#define GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION_PACK(type) \
   GRAPHENE_EXTERNAL_SERIALIZATION_PACK(/*not extern*/, type)

#define GRAPHENE_NAME_TO_OBJECT_TYPE(x, prefix, name) BOOST_PP_CAT(prefix, BOOST_PP_CAT(name, _object_type))
#define GRAPHENE_NAME_TO_ID_TYPE(x, y, name) BOOST_PP_CAT(name, _id_type)
#define GRAPHENE_DECLARE_ID(x, space_prefix_seq, name) \
    using BOOST_PP_CAT(name, _id_type) = object_id<BOOST_PP_TUPLE_ELEM(2, 0, space_prefix_seq), \
                            GRAPHENE_NAME_TO_OBJECT_TYPE(x, BOOST_PP_TUPLE_ELEM(2, 1, space_prefix_seq), name)>;
#define GRAPHENE_REFLECT_ID(x, id_namespace, name) FC_REFLECT_TYPENAME(graphene::id_namespace::name)

#define GRAPHENE_DEFINE_IDS(id_namespace, object_space, object_type_prefix, names_seq) \
   namespace graphene { namespace id_namespace { \
   \
   enum BOOST_PP_CAT(object_type_prefix, object_type) { \
      BOOST_PP_SEQ_ENUM(BOOST_PP_SEQ_TRANSFORM(GRAPHENE_NAME_TO_OBJECT_TYPE, object_type_prefix, names_seq)) \
   }; \
   \
   BOOST_PP_SEQ_FOR_EACH(GRAPHENE_DECLARE_ID, (object_space, object_type_prefix), names_seq) \
   \
   } } \
   \
   FC_REFLECT_ENUM(graphene::id_namespace::BOOST_PP_CAT(object_type_prefix, object_type), \
                   BOOST_PP_SEQ_TRANSFORM(GRAPHENE_NAME_TO_OBJECT_TYPE, object_type_prefix, names_seq)) \
   BOOST_PP_SEQ_FOR_EACH(GRAPHENE_REFLECT_ID, id_namespace, BOOST_PP_SEQ_TRANSFORM(GRAPHENE_NAME_TO_ID_TYPE, , names_seq))

namespace graphene { namespace protocol {
using namespace graphene::db;

using std::map;
using std::vector;
using std::unordered_map;
using std::string;
using std::deque;
using std::shared_ptr;
using std::weak_ptr;
using std::unique_ptr;
using std::set;
using std::pair;
using std::enable_shared_from_this;
using std::tie;
using std::make_pair;

using fc::variant_object;
using fc::variant;
using fc::enum_type;
using fc::optional;
using fc::unsigned_int;
using fc::time_point_sec;
using fc::time_point;
using fc::safe;
using fc::flat_map;
using fc::flat_set;
using fc::static_variant;
using fc::ecc::range_proof_type;
using fc::ecc::range_proof_info;
using fc::ecc::commitment_type;
struct void_t{};

using private_key_type = fc::ecc::private_key;
using chain_id_type = fc::sha256;
using ratio_type = boost::rational<int32_t>;

//------------------------------------------------------------------------------
// public_key_type: restored as legacy 33-byte secp256k1 wrapper.
// PQ keys use the separate pq_public_key_type (see pq_key.hpp).
//------------------------------------------------------------------------------
struct public_key_type
{
   fc::ecc::public_key_data _key;

   public_key_type() : _key() {}
   public_key_type( const fc::ecc::public_key_data& data ) : _key( data ) {}
   public_key_type( const fc::ecc::public_key& pubkey );
   explicit public_key_type( const std::string& base58str );

   explicit operator fc::ecc::public_key_data() const { return _key; }
   explicit operator fc::ecc::public_key() const { return fc::ecc::public_key( _key ); }
   explicit operator std::string() const;

   uint8_t which() const { return 0; }  // Always tag 0 (legacy secp256k1)

   static bool is_valid( const std::string& base58str, const std::string& prefix = GRAPHENE_ADDRESS_PREFIX );
};

inline bool operator == ( const public_key_type& p1, const public_key_type& p2 ) { return p1._key == p2._key; }
inline bool operator != ( const public_key_type& p1, const public_key_type& p2 ) { return p1._key != p2._key; }

// WIRE-6: upstream-compatible ordering. order by address(a) < address(b), where
// address = ripemd160( sha512( compressed_ecc_public_key ) ), not by raw key
// bytes. Defined in types.cpp (address.hpp includes this header, so the
// definition cannot live here without a circular include).
bool operator <  ( const public_key_type& p1, const public_key_type& p2 );

class pubkey_comparator {
public:
    inline bool operator()( const public_key_type& a, const public_key_type& b ) const {
        return a < b;
    }
};

//------------------------------------------------------------------------------
// pq_public_key_type: new post-quantum key type with stable tags.
//   0 = ML-DSA-87 (2592 B public key)
//   1 = ML-DSA-65 (1952 B public key, reserved, not implemented)
//   2 = SLH-DSA (32/64 B key, agility registry only)
//   3 = SHA-256 key commitment (32 B)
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

   fc::sha256 key_id() const;  // Spec F.1 / BSIP-151: SHA-256(tag || data)

   std::string to_string() const;
   static pq_public_key_type from_string( const std::string& s );
};

inline bool operator == ( const pq_public_key_type& p1, const pq_public_key_type& p2 ) { return p1._tag == p2._tag && p1._data == p2._data; }
inline bool operator != ( const pq_public_key_type& p1, const pq_public_key_type& p2 ) { return p1._tag != p2._tag || p1._data != p2._data; }
inline bool operator <  ( const pq_public_key_type& p1, const pq_public_key_type& p2 ) { return std::tie(p1._tag, p1._data) < std::tie(p2._tag, p2._data); }

//------------------------------------------------------------------------------
// pq_kem_key_type: ML-KEM-1024 encapsulation key for PQ memos.
//   Tag 0 = ML-KEM-1024 encapsulation key (1568 B)
//   Uses BTSKEM base58 prefix with SHA-384 checksum.
//   Separate from pq_public_key_type to avoid confusion with signature keys.
//------------------------------------------------------------------------------
struct pq_kem_key_type
{
   uint8_t  _tag = 0;   // 0 = ML-KEM-1024 encapsulation key (1568 B)
   std::vector<char> _data;

   pq_kem_key_type() : _tag(0) {}
   pq_kem_key_type( const std::vector<char>& data ) : _tag(0), _data(data)
   {
      FC_ASSERT( data.size() == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
                 "pq_kem_key_type: ML-KEM-1024 EK must be ${n} bytes, got ${a}",
                 ("n", fc::ML_KEM_1024_ENCAP_KEY_SIZE)("a", data.size()) );
   }
   pq_kem_key_type( const char* data, size_t size ) : _tag(0), _data(data, data + size)
   {
      FC_ASSERT( size == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
                 "pq_kem_key_type: ML-KEM-1024 EK must be ${n} bytes, got ${a}",
                 ("n", fc::ML_KEM_1024_ENCAP_KEY_SIZE)("a", size) );
   }

   uint8_t  which() const { return _tag; }
   const std::vector<char>& data() const { return _data; }
   size_t   data_size() const { return _data.size(); }

   fc::sha256 key_id() const;  // Spec F.1 / BSIP-151: SHA-384(tag || data)[0:32]

   std::string to_string() const;
   static pq_kem_key_type from_string( const std::string& s );
};

inline bool operator == ( const pq_kem_key_type& p1, const pq_kem_key_type& p2 ) { return p1._tag == p2._tag && p1._data == p2._data; }
inline bool operator != ( const pq_kem_key_type& p1, const pq_kem_key_type& p2 ) { return p1._tag != p2._tag || p1._data != p2._data; }
inline bool operator <  ( const pq_kem_key_type& p1, const pq_kem_key_type& p2 ) { return std::tie(p1._tag, p1._data) < std::tie(p2._tag, p2._data); }

enum asset_issuer_permission_flags {
    charge_market_fee    = 0x01,
    white_list           = 0x02,
    override_authority   = 0x04,
    transfer_restricted  = 0x08,
    disable_force_settle = 0x10,
    global_settle        = 0x20,
    disable_confidential = 0x40,
    witness_fed_asset    = 0x80,
    committee_fed_asset  = 0x100,
    lock_max_supply      = 0x200,
    disable_new_supply   = 0x400,
    disable_mcr_update   = 0x800,
    disable_icr_update   = 0x1000,
    disable_mssr_update  = 0x2000,
    disable_bsrm_update  = 0x4000,
    disable_collateral_bidding = 0x8000
};

/// The bits that can be used in asset issuer permissions for non-UIA assets
const static uint16_t ASSET_ISSUER_PERMISSION_MASK =
        charge_market_fee
        | white_list
        | override_authority
        | transfer_restricted
        | disable_force_settle
        | global_settle
        | disable_confidential
        | witness_fed_asset
        | committee_fed_asset
        | lock_max_supply
        | disable_new_supply
        | disable_mcr_update
        | disable_icr_update
        | disable_mssr_update
        | disable_bsrm_update
        | disable_collateral_bidding;
/// The "enable" bits for non-UIA assets
const static uint16_t ASSET_ISSUER_PERMISSION_ENABLE_BITS_MASK =
        charge_market_fee
        | white_list
        | override_authority
        | transfer_restricted
        | disable_force_settle
        | global_settle
        | disable_confidential
        | witness_fed_asset
        | committee_fed_asset;
/// The "disable" bits for non-UIA assets
const static uint16_t ASSET_ISSUER_PERMISSION_DISABLE_BITS_MASK =
        lock_max_supply
        | disable_new_supply
        | disable_mcr_update
        | disable_icr_update
        | disable_mssr_update
        | disable_bsrm_update
        | disable_collateral_bidding;
/// The bits that can be used in asset issuer permissions for UIA assets
const static uint16_t UIA_ASSET_ISSUER_PERMISSION_MASK =
        charge_market_fee
        | white_list
        | override_authority
        | transfer_restricted
        | disable_confidential
        | lock_max_supply
        | disable_new_supply;
/// The bits that can be used in asset issuer permissions for UIA assets before hf48/75
const static uint16_t DEFAULT_UIA_ASSET_ISSUER_PERMISSION =
        charge_market_fee
        | white_list
        | override_authority
        | transfer_restricted
        | disable_confidential;
/// The bits that can be used in asset issuer permissions for non-UIA assets but not for UIA assets
const static uint16_t NON_UIA_ONLY_ISSUER_PERMISSION_MASK =
        ASSET_ISSUER_PERMISSION_MASK ^ UIA_ASSET_ISSUER_PERMISSION_MASK;
/// The bits that can be used in asset issuer permissions but can not be used in flags
const static uint16_t PERMISSION_ONLY_MASK =
        global_settle
        | disable_mcr_update
        | disable_icr_update
        | disable_mssr_update
        | disable_bsrm_update;
/// The bits that can be used in flags for non-UIA assets
const static uint16_t VALID_FLAGS_MASK = ASSET_ISSUER_PERMISSION_MASK & (uint16_t)(~PERMISSION_ONLY_MASK);
/// The bits that can be used in flags for UIA assets
const static uint16_t UIA_VALID_FLAGS_MASK = UIA_ASSET_ISSUER_PERMISSION_MASK;

enum reserved_spaces {
    relative_protocol_ids = 0,
    protocol_ids          = 1,
    implementation_ids    = 2
};

inline bool is_relative(object_id_type o) { return o.space() == 0; }

using block_id_type = fc::ripemd160;
using checksum_type = fc::ripemd160;
using transaction_id_type = fc::ripemd160;
using digest_type = fc::sha256;
using signature_type = fc::ecc::compact_signature;
using share_type = safe<int64_t>;
using weight_type = uint16_t;

struct fee_schedule;

} }  // graphene::protocol

FC_REFLECT( graphene::protocol::public_key_type, (_key) )
FC_REFLECT( graphene::protocol::pq_public_key_type, (_tag)(_data) )
FC_REFLECT( graphene::protocol::pq_kem_key_type, (_tag)(_data) )

namespace fc {


template<>
struct get_typename<std::shared_ptr<const graphene::protocol::fee_schedule>> { static const char* name() {
    return "shared_ptr<const fee_schedule>";
} };
template<>
struct get_typename<std::shared_ptr<graphene::protocol::fee_schedule>> { static const char* name() {
    return "shared_ptr<fee_schedule>";
} };
void from_variant( const fc::variant& var, std::shared_ptr<const graphene::protocol::fee_schedule>& vo,
                   uint32_t max_depth = 2 );

} // fc::raw


/// Object types in the Protocol Space (enum object_type (1.x.x))
GRAPHENE_DEFINE_IDS(protocol, protocol_ids, /*protocol objects are not prefixed*/,
                    /* 1.0.x  */ (null) // no data
                    /* 1.1.x  */ (base) // no data
                    /* 1.2.x  */ (account)
                    /* 1.3.x  */ (asset)
                    /* 1.4.x  */ (force_settlement)
                    /* 1.5.x  */ (committee_member)
                    /* 1.6.x  */ (witness)
                    /* 1.7.x  */ (limit_order)
                    /* 1.8.x  */ (call_order)
                    /* 1.9.x  */ (custom) // unused
                    /* 1.10.x */ (proposal)
                    /* 1.11.x */ (operation_history) // strictly speaking it is not in protocol
                    /* 1.12.x */ (withdraw_permission)
                    /* 1.13.x */ (vesting_balance)
                    /* 1.14.x */ (worker)
                    /* 1.15.x */ (balance)
                    /* 1.16.x */ (htlc)
                    /* 1.17.x */ (custom_authority)
                    /* 1.18.x */ (ticket)
                    /* 1.19.x */ (liquidity_pool)
                    /* 1.20.x */ (samet_fund)
                    /* 1.21.x */ (credit_offer)
                    /* 1.22.x */ (credit_deal)
                    /* 1.23.x */ (key_balance) // BTS-KA-1: key balance object (Fork 3)
                    /* 1.24.x */ (oracle)       // Track-B (stealth 1.23, +1)
                    /* 1.25.x */ (reference_asset) // Track-B (stealth 1.24, +1)
                    /* 1.26.x */ (vault)         // Track-B (stealth 1.25, +1)
                    /* 1.27.x */ (vault_bond)    // Track-B (stealth 1.26, +1)
                    /* 1.28.x */ (producer_bond) // Track-B (stealth 1.27, +1)
                    /* 1.29.x */ (vault_challenge) // Track-B (stealth 1.28, +1)
                    /* 1.30.x */ (oracle_dispute) // Track-B (stealth 1.29, +1)
                    /* 1.31.x */ (winddown_vault) // Track-B (stealth 1.30, +1)
                    /* 1.32.x */ (winddown_claim) // Track-B (stealth 1.31, +1)
                    /* 1.33.x */ (reward_pool)   // Track-B (stealth 1.32, +1)
                    /* 1.34.x */ (guard_state)   // Track-B (stealth 1.33, +1)
                    /* 1.35.x */ (tripwire_state) // Track-B (stealth 1.34, +1)
                    /* 1.36.x */ (recovery_state) // Track-B (stealth 1.35, +1)
                    /* 1.37.x */ (seasoning)     // Track-B (stealth 1.36, +1)
                    /* 1.38.x */ (reserve)       // Track-B (stealth 1.37, +1)
                    /* 1.39.x */ (offset_pool)   // Track-B (stealth 1.38, +1)
                    /* 1.40.x */ (accs_gateway)  // Track-B (stealth 1.39, +1)
                    /* 1.41.x */ (accs_orderbook) // Track-B (stealth 1.40, +1)
                    /* 1.42.x */ (accs_offer)    // Track-B (stealth 1.41, +1)
                    /* 1.43.x */ (accs_consumed_tx) // Track-B (stealth 1.42, +1)
                   )

FC_REFLECT_TYPENAME(graphene::protocol::share_type)
FC_REFLECT(graphene::protocol::void_t,)

FC_REFLECT_ENUM(graphene::protocol::asset_issuer_permission_flags,
                (charge_market_fee)
                (white_list)
                (transfer_restricted)
                (override_authority)
                (disable_force_settle)
                (global_settle)
                (disable_confidential)
                (witness_fed_asset)
                (committee_fed_asset)
                (lock_max_supply)
                (disable_new_supply)
                (disable_mcr_update)
                (disable_icr_update)
                (disable_mssr_update)
                (disable_bsrm_update)
                (disable_collateral_bidding)
               )


// Include the exact-size PQ key codec here so every translation unit that
// includes the fundamental protocol types also sees its fc::raw overloads and
// the reflected-dispatch specialization. Without this, a nested
// pq_public_key_type (map value, pair member, static_variant alternative)
// would serialize through the reflected member layout (length-prefixed
// vector<char>) instead of the exact-size BSIP-137 format. pq_key.hpp includes
// this header first, so the include guard makes the ordering safe.
#include <graphene/protocol/pq_key.hpp>
