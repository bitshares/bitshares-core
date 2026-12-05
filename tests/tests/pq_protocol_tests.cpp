/*
 * Copyright (c) 2026 BitShares contributors.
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

// Protocol-level tests for the post-quantum building blocks of BSIP PQ-A (HF-PQ1).

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/pq.hpp>
#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/fee_schedule.hpp>

#include <fc/crypto/digest.hpp>
#include <fc/io/raw.hpp>
#include <fc/io/json.hpp>
#include <fc/crypto/base58.hpp>
#include <fc/crypto/ripemd160.hpp>

#include <cstring>
#include <map>

using namespace graphene::protocol;

namespace {

   fc::pq::private_key test_key( fc::pq::scheme s, const std::string& label )
   {
      return fc::pq::private_key::from_seed( s, fc::sha256::hash( "pq-protocol-test/" + label ) );
   }

   public_key_type ecdsa_key( const std::string& label )
   {
      return fc::ecc::private_key::regenerate( fc::sha256::hash( label ) ).get_public_key();
   }

   const fc::pq::scheme lattice = fc::pq::scheme::ml_dsa_65;
   const fc::pq::scheme hashed  = fc::pq::scheme::slh_dsa_sha2_128f;

   const authority_lookup no_accounts = []( account_id_type ) -> const authority* { return nullptr; };

} // anonymous namespace

BOOST_AUTO_TEST_SUITE( pq_protocol_tests )

BOOST_AUTO_TEST_CASE( commitment_keys )
{
   for( auto s : { fc::pq::scheme::ml_dsa_65, fc::pq::scheme::ml_dsa_87, fc::pq::scheme::slh_dsa_sha2_128s,
                   fc::pq::scheme::slh_dsa_sha2_128f, fc::pq::scheme::slh_dsa_sha2_192s,
                   fc::pq::scheme::slh_dsa_shake_256s } )
   {
      const auto k = test_key( s, "commit" );
      const public_key_type c = pq_commitment_key( k.get_public_key() );
      BOOST_CHECK( is_pq_commitment( c ) );
      BOOST_REQUIRE( pq_commitment_scheme( c ).valid() );
      BOOST_CHECK( *pq_commitment_scheme( c ) == s );
      BOOST_CHECK_EQUAL( static_cast<uint8_t>( c.key_data[0] ),
                         fc::pq::commitment_prefix_base + static_cast<uint8_t>( s ) );
      // the remaining 32 bytes are SHA3-256 of the public key
      const auto& pk = k.get_public_key().data();
      const fc::sha256 h = fc::pq::sha3_256( pk.data(), pk.size() );
      BOOST_CHECK( std::memcmp( h.data(), c.key_data.data() + 1, 32 ) == 0 );
   }

   // secp256k1 keys are never commitments
   for( int i = 0; i < 32; ++i )
   {
      const auto k = ecdsa_key( "ecdsa-" + std::to_string( i ) );
      BOOST_CHECK( !is_pq_commitment( k ) );
      BOOST_CHECK( !pq_commitment_scheme( k ).valid() );
   }

   // reserved ids are commitments that name no known scheme
   fc::ecc::public_key_data reserved;
   reserved[0] = static_cast<char>( fc::pq::commitment_prefix_base + 0x0e );
   BOOST_CHECK( is_pq_commitment( public_key_type( reserved ) ) );
   BOOST_CHECK( !pq_commitment_scheme( public_key_type( reserved ) ).valid() );
   // 0x10 itself (scheme id 0, "unknown") and 0x20 are outside the range
   reserved[0] = static_cast<char>( fc::pq::commitment_prefix_base );
   BOOST_CHECK( !is_pq_commitment( public_key_type( reserved ) ) );
   reserved[0] = static_cast<char>( fc::pq::commitment_prefix_base + 0x10 );
   BOOST_CHECK( !is_pq_commitment( public_key_type( reserved ) ) );

   BOOST_CHECK_THROW( pq_commitment_key( fc::pq::public_key() ), fc::exception );
}

BOOST_AUTO_TEST_CASE( commitment_text_form )
{
   const std::string prefix = GRAPHENE_ADDRESS_PREFIX;
   for( auto s : { lattice, hashed } )
   {
      const public_key_type c = pq_commitment_key( test_key( s, "text" ).get_public_key() );
      const std::string text = static_cast<std::string>( c );
      BOOST_CHECK_EQUAL( text.substr( 0, prefix.size() + 2 ), prefix + "PQ" );
      BOOST_CHECK( public_key_type( text ) == c );
      // JSON uses the same text form
      const auto v = fc::variant( c, 2 );
      BOOST_CHECK_EQUAL( v.as_string(), text );
      BOOST_CHECK( v.as<public_key_type>( 2 ) == c );

      // the legacy text form of the same bytes is still accepted
      public_key_type::binary_key k;
      k.data = c.key_data;
      k.check = fc::ripemd160::hash( (char*) k.data.data(), k.data.size() )._hash[0].value();
      const auto data = fc::raw::pack( k );
      const std::string legacy = prefix + fc::to_base58( data.data(), data.size() );
      BOOST_CHECK( public_key_type( legacy ) == c );

      // a broken checksum is rejected
      std::string broken = text;
      broken.back() = ( broken.back() == '1' ? '2' : '1' );
      BOOST_CHECK_THROW( public_key_type{ broken }, fc::exception );
   }

   // secp256k1 keys keep the legacy form, also when their base58 text starts with "PQ"
   int pq_like = 0;
   for( int i = 0; i < 4000 && pq_like < 3; ++i )
   {
      const public_key_type k = ecdsa_key( "text-" + std::to_string( i ) );
      const std::string text = static_cast<std::string>( k );
      BOOST_CHECK( text.substr( prefix.size(), 2 ) != "PQ" || !is_pq_commitment( k ) );
      BOOST_CHECK( public_key_type( text ) == k );
      if( text.compare( prefix.size(), 2, "PQ" ) == 0 )
         ++pq_like;
   }

   // the PQ form is refused for bytes that are not a commitment
   {
      const public_key_type k = ecdsa_key( "text-ecdsa" );
      public_key_type::binary_key b;
      b.data = k.key_data;
      b.check = fc::ripemd160::hash( (char*) b.data.data(), b.data.size() )._hash[0].value();
      const auto data = fc::raw::pack( b );
      const std::string fake = prefix + "PQ" + fc::to_base58( data.data(), data.size() );
      BOOST_CHECK_THROW( public_key_type{ fake }, fc::exception );
   }
}

BOOST_AUTO_TEST_CASE( pq_signature_provides_commitment )
{
   const digest_type digest = fc::sha256::hash( std::string( "transaction digest" ) );
   const digest_type other  = fc::sha256::hash( std::string( "another digest" ) );

   for( auto s : { lattice, hashed } )
   {
      const auto k = test_key( s, "sign" );
      pq_signature sig{ k.get_public_key(), k.sign( digest ), {} };
      BOOST_CHECK_NO_THROW( sig.validate() );

      const auto provided = sig.provided_key( digest );
      BOOST_REQUIRE( provided.valid() );
      BOOST_CHECK( *provided == pq_commitment_key( k.get_public_key() ) );

      // wrong digest, disabled scheme
      BOOST_CHECK( !sig.provided_key( other ).valid() );
      BOOST_CHECK( !sig.provided_key( digest, { static_cast<uint8_t>( s ) } ).valid() );

      // a valid signature under a different key of the same scheme provides nothing
      const auto k2 = test_key( s, "sign-2" );
      pq_signature swapped{ k2.get_public_key(), sig.signature, {} };
      BOOST_CHECK( !swapped.provided_key( digest ).valid() );

      // binary round trip keeps the signature valid
      const auto packed = fc::raw::pack( sig );
      const auto unpacked = fc::raw::unpack<pq_signature>( packed );
      BOOST_CHECK( unpacked == sig );
      BOOST_CHECK( unpacked.provided_key( digest ).valid() );

      // JSON round trip
      const auto json = fc::json::to_string( sig );
      const auto from_json = fc::json::from_string( json ).as<pq_signature>( 200 );
      BOOST_CHECK( from_json == sig );
   }

   // structural checks
   const auto kl = test_key( lattice, "struct" );
   const auto kh = test_key( hashed, "struct" );
   pq_signature mixed{ kl.get_public_key(), kh.sign( digest ), {} };
   BOOST_CHECK_THROW( mixed.validate(), fc::exception );
   BOOST_CHECK_THROW( mixed.provided_key( digest ), fc::exception );

   pq_signature empty;
   BOOST_CHECK_THROW( empty.validate(), fc::exception );

   pq_signature with_ext{ kl.get_public_key(), kl.sign( digest ), {} };
   with_ext.extensions.insert( void_t() );
   BOOST_CHECK_THROW( with_ext.validate(), fc::exception );
}

BOOST_AUTO_TEST_CASE( pq_signature_rejects_wrong_sizes )
{
   const auto k = test_key( lattice, "size" );
   const digest_type digest = fc::sha256::hash( std::string( "size" ) );
   pq_signature sig{ k.get_public_key(), k.sign( digest ), {} };
   auto packed = fc::raw::pack( sig );

   // truncation anywhere must fail to unpack
   for( size_t cut : { size_t(1), size_t(10), packed.size() / 2, packed.size() - 2 } )
   {
      std::vector<char> truncated( packed.begin(), packed.end() - cut );
      BOOST_CHECK_THROW( fc::raw::unpack<pq_signature>( truncated ), fc::exception );
   }
   // a signature length that does not match the scheme is rejected before allocation
   BOOST_CHECK_THROW( fc::pq::signature( lattice, std::vector<char>( 10 ) ), fc::exception );
   BOOST_CHECK_THROW( fc::pq::public_key( hashed, std::vector<char>( 1952 ) ), fc::exception );
}

BOOST_AUTO_TEST_CASE( dual_family_rule )
{
   const public_key_type l1 = pq_commitment_key( test_key( lattice, "l1" ).get_public_key() );
   const public_key_type l2 = pq_commitment_key( test_key( fc::pq::scheme::ml_dsa_87, "l2" ).get_public_key() );
   const public_key_type h1 = pq_commitment_key( test_key( hashed, "h1" ).get_public_key() );
   const public_key_type h2 = pq_commitment_key( test_key( fc::pq::scheme::slh_dsa_sha2_128s, "h2" ).get_public_key() );
   const public_key_type e1 = ecdsa_key( "e1" );
   fc::ecc::public_key_data rd;
   rd[0] = static_cast<char>( fc::pq::commitment_prefix_base + 0x0e );
   const public_key_type reserved( rd );
   const uint32_t depth = 2;

   // 2-of-2: one lattice key and one hash-based key
   authority a( 2, l1, 1, h1, 1 );
   BOOST_CHECK( is_dual_family_authority( a, no_accounts, depth ) );
   BOOST_CHECK( !can_be_satisfied_by_family( a, fc::pq::family::lattice, no_accounts, depth ) );

   // 1-of-2: either family alone suffices
   a.weight_threshold = 1;
   BOOST_CHECK( !is_dual_family_authority( a, no_accounts, depth ) );

   // two lattice keys: lattice alone suffices
   authority b( 2, l1, 1, l2, 1 );
   BOOST_CHECK( !is_dual_family_authority( b, no_accounts, depth ) );

   // a legacy key counts towards both families: 2-of-3 with an ECDSA key is not dual-family
   authority c( 2, l1, 1, h1, 1, e1, 1 );
   BOOST_CHECK( !is_dual_family_authority( c, no_accounts, depth ) );
   // ... but 3-of-3 is
   c.weight_threshold = 3;
   BOOST_CHECK( is_dual_family_authority( c, no_accounts, depth ) );

   // address authorities count like ECDSA keys
   authority d( 2, l1, 1, h1, 1 );
   d.address_auths[ address( e1 ) ] = 1;
   BOOST_CHECK( !is_dual_family_authority( d, no_accounts, depth ) );

   // reserved ids count towards neither family
   authority e( 2, l1, 1, reserved, 1 );
   BOOST_CHECK( is_dual_family_authority( e, no_accounts, depth ) );

   // weights matter, not counts
   authority f( 3, l1, 1, l2, 1, h1, 1, h2, 2 );
   BOOST_CHECK( !is_dual_family_authority( f, no_accounts, depth ) );   // h1 + h2 = 3
   f.weight_threshold = 4;
   BOOST_CHECK( is_dual_family_authority( f, no_accounts, depth ) );

   // a zero threshold is never dual-family
   authority z;
   BOOST_CHECK( !is_dual_family_authority( z, no_accounts, depth ) );

   // account authorities: resolved recursively through the lookup
   const account_id_type lattice_only( 100 ), hashed_only( 101 ), dual( 102 ), deep( 103 );
   std::map<account_id_type, authority> accounts;
   accounts[ lattice_only ] = authority( 1, l1, 1 );
   accounts[ hashed_only ]  = authority( 1, h1, 1 );
   accounts[ dual ]         = authority( 2, l2, 1, h2, 1 );
   accounts[ deep ]         = authority( 1, dual, 1 );
   const authority_lookup lookup = [&accounts]( account_id_type id ) -> const authority* {
      auto itr = accounts.find( id );
      return itr == accounts.end() ? nullptr : &itr->second;
   };

   authority g( 2, lattice_only, 1, hashed_only, 1 );
   BOOST_CHECK( is_dual_family_authority( g, lookup, depth ) );
   authority h( 1, dual, 1 );
   BOOST_CHECK( is_dual_family_authority( h, lookup, depth ) );
   authority i( 1, deep, 1 );
   BOOST_CHECK( is_dual_family_authority( i, lookup, depth ) );
   // beyond the depth limit an account counts towards both families
   BOOST_CHECK( !is_dual_family_authority( i, lookup, 1 ) );
   // a missing account also counts towards both
   authority j( 2, l1, 1, account_id_type( 999 ), 1 );
   BOOST_CHECK( !is_dual_family_authority( j, lookup, depth ) );
}

BOOST_AUTO_TEST_CASE( signature_fees )
{
   pq_fee_parameters p;
   p.default_fee = 100;
   p.fee_per_signature[ static_cast<uint8_t>( hashed ) ] = 2500;

   BOOST_CHECK_EQUAL( pq_signature_fee( {}, p ).value, 0 );
   BOOST_CHECK_EQUAL( pq_signature_fee( { { lattice, 3 } }, p ).value, 300 );
   BOOST_CHECK_EQUAL( pq_signature_fee( { { lattice, 1 }, { hashed, 2 } }, p ).value, 5100 );

   // overflow and negative fees are rejected
   pq_fee_parameters big;
   big.default_fee = GRAPHENE_MAX_SHARE_SUPPLY;
   BOOST_CHECK_EQUAL( pq_signature_fee( { { lattice, 1 } }, big ).value, GRAPHENE_MAX_SHARE_SUPPLY );
   BOOST_CHECK_THROW( pq_signature_fee( { { lattice, 2 } }, big ), fc::exception );
   BOOST_CHECK_THROW( pq_signature_fee( { { lattice, 0xffffffffu }, { hashed, 0xffffffffu } }, big ),
                      fc::exception );
   pq_fee_parameters neg;
   neg.default_fee = -1;
   BOOST_CHECK_THROW( pq_signature_fee( { { lattice, 1 } }, neg ), fc::exception );

   // serialization round trip
   const auto packed = fc::raw::pack( p );
   const auto q = fc::raw::unpack<pq_fee_parameters>( packed );
   BOOST_CHECK( q.fee_per_signature == p.fee_per_signature );
   BOOST_CHECK_EQUAL( q.default_fee.value, p.default_fee.value );
}

BOOST_AUTO_TEST_CASE( chain_options_validation )
{
   const uint8_t ml65  = static_cast<uint8_t>( fc::pq::scheme::ml_dsa_65 );
   const uint8_t ml87  = static_cast<uint8_t>( fc::pq::scheme::ml_dsa_87 );
   const uint8_t slh_f = static_cast<uint8_t>( fc::pq::scheme::slh_dsa_sha2_128f );

   pq_chain_options o;
   BOOST_CHECK_NO_THROW( o.validate() );

   o.disabled_pq_schemes = { ml65, ml87 };      // one family
   BOOST_CHECK_NO_THROW( o.validate() );
   o.disabled_pq_schemes.insert( slh_f );       // both families: PQ-B section 2 rule 1
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.disabled_pq_schemes = { slh_f };
   BOOST_CHECK_NO_THROW( o.validate() );
   o.disabled_pq_schemes = { 0x0e };            // reserved id
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.disabled_pq_schemes.clear();

   o.signature_fees.default_fee = -1;
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.signature_fees.default_fee = GRAPHENE_MAX_SHARE_SUPPLY + 1;
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.signature_fees.default_fee = 10;
   o.signature_fees.fee_per_signature[ 0 ] = 1;  // "unknown" scheme
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.signature_fees.fee_per_signature.clear();
   o.signature_fees.fee_per_signature[ slh_f ] = -5;
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.signature_fees.fee_per_signature[ slh_f ] = 5;
   BOOST_CHECK_NO_THROW( o.validate() );

   o.max_pq_signatures_per_trx = 0;
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.max_pq_signatures_per_trx = 16;
   o.maximum_transaction_signature_size = 0;
   BOOST_CHECK_THROW( o.validate(), fc::exception );
   o.maximum_transaction_signature_size = 65536;

   // chain_parameters validation runs the extension check
   chain_parameters cp;
   cp.extensions.value.pq_options = o;
   BOOST_CHECK_NO_THROW( cp.validate() );
   cp.extensions.value.pq_options->disabled_pq_schemes = { ml65, slh_f };
   BOOST_CHECK_THROW( cp.validate(), fc::exception );

   // PQ-B section 6: fee per signature capped at 10 x transfer fee
   {
      auto fees = std::make_shared<fee_schedule>();
      transfer_operation::fee_params_t tp;
      tp.fee = 100;
      fees->parameters.insert( tp );
      fees->scale = GRAPHENE_100_PERCENT;
      chain_parameters cpf;
      cpf.current_fees = fees;
      pq_chain_options fo;
      fo.signature_fees.default_fee = 1000;
      fo.signature_fees.fee_per_signature[ slh_f ] = 1000;
      cpf.extensions.value.pq_options = fo;
      BOOST_CHECK_NO_THROW( cpf.validate() );
      cpf.extensions.value.pq_options->signature_fees.fee_per_signature[ slh_f ] = 1001;
      BOOST_CHECK_THROW( cpf.validate(), fc::exception );
      cpf.extensions.value.pq_options->signature_fees.fee_per_signature[ slh_f ] = 1000;
      cpf.extensions.value.pq_options->signature_fees.default_fee = 1001;
      BOOST_CHECK_THROW( cpf.validate(), fc::exception );
      cpf.extensions.value.pq_options->signature_fees.default_fee = 1000;
      // the cap follows the scaled transfer fee: halving the scale halves the cap
      fees->scale = GRAPHENE_100_PERCENT / 2;
      BOOST_CHECK_THROW( cpf.validate(), fc::exception );
      cpf.extensions.value.pq_options->signature_fees.fee_per_signature[ slh_f ] = 500;
      cpf.extensions.value.pq_options->signature_fees.default_fee = 500;
      BOOST_CHECK_NO_THROW( cpf.validate() );
      // free transfers allow only free signatures
      tp.fee = 0;
      fees->parameters.clear();
      fees->parameters.insert( tp );
      BOOST_CHECK_THROW( cpf.validate(), fc::exception );
      BOOST_CHECK_NO_THROW( validate_pq_fee_cap( pq_fee_parameters(), 0 ) );
   }

   // PQ-B section 2 rule 2: a committee proposal must not add hash-based ids
   fc::optional<pq_chain_options> none;
   pq_chain_options lattice_off;  lattice_off.disabled_pq_schemes = { ml65 };
   pq_chain_options hash_off;     hash_off.disabled_pq_schemes = { slh_f };
   BOOST_CHECK_NO_THROW( validate_pq_options_change( none, none ) );
   BOOST_CHECK_NO_THROW( validate_pq_options_change( none, lattice_off ) );
   BOOST_CHECK_THROW( validate_pq_options_change( none, hash_off ), fc::exception );
   BOOST_CHECK_THROW( validate_pq_options_change( lattice_off, hash_off ), fc::exception );
   // keeping an already disabled hash-based id, or re-enabling it, is allowed
   BOOST_CHECK_NO_THROW( validate_pq_options_change( hash_off, hash_off ) );
   BOOST_CHECK_NO_THROW( validate_pq_options_change( hash_off, pq_chain_options() ) );

   // serialization round trip, also inside chain_parameters
   cp.extensions.value.pq_options = hash_off;
   const auto packed = fc::raw::pack( cp );
   const auto cp2 = fc::raw::unpack<chain_parameters>( packed );
   BOOST_REQUIRE( cp2.extensions.value.pq_options.valid() );
   BOOST_CHECK( cp2.extensions.value.pq_options->disabled_pq_schemes == hash_off.disabled_pq_schemes );
}

BOOST_AUTO_TEST_SUITE_END()
