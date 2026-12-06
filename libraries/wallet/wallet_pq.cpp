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

// Post-quantum wallet support (POST_QUANTUM_MIGRATION.md, Phase 2, non-consensus).
//
// The wallet keeps one post-quantum master seed, encrypted with the wallet password into
// wallet_data::pq_cipher_seed. All post-quantum keys are derived from it on demand with
// fc::pq::derive_seed / fc::pq::hybrid::private_key::derive. No consensus rule uses these
// keys yet: they can be generated, published, used to sign digests and to encrypt
// off-chain messages, so that integrators can test before HF-PQ1.

#include <fc/crypto/aes.hpp>
#include <fc/crypto/hex.hpp>
#include <fc/crypto/rand.hpp>
#include <fc/io/raw.hpp>

#include <graphene/protocol/account.hpp>
#include <graphene/protocol/pq_recovery.hpp>
#include <graphene/protocol/transaction_v2.hpp>

#include "wallet_api_impl.hpp"
#include <graphene/wallet/wallet.hpp>

#include <algorithm>
#include <cctype>

namespace graphene { namespace wallet {

namespace {

   constexpr size_t pq_min_master_seed_size = 32;
   constexpr size_t pq_max_master_seed_size = 64;
   constexpr size_t pq_seed_salt_size       = 32;
   const string     pq_seed_key_label       = "BTS-PQ-WALLET-SEED/v1";
   const string     pq_message_aad_label    = "BTS-PQ-MSG/v1/";

   void wipe( vector<char>& v )
   {
      volatile char* p = v.data();
      for( size_t i = 0; i < v.size(); ++i )
         p[i] = 0;
      v.clear();
   }

   void wipe( string& s )
   {
      volatile char* p = &s[0];
      for( size_t i = 0; i < s.size(); ++i )
         p[i] = 0;
      s.clear();
   }

   vector<char> random_bytes( size_t n )
   {
      vector<char> out( n );
      fc::rand_bytes( out.data(), static_cast<int>( n ) );
      return out;
   }

   string to_hex( const vector<char>& v ) { return fc::to_hex( v.data(), v.size() ); }

   template<typename Array>
   string array_to_hex( const Array& a )
   {
      return fc::to_hex( reinterpret_cast<const char*>( a.data() ), a.size() );
   }

   vector<char> from_hex( const string& hex, size_t max_size, const char* what )
   {
      FC_ASSERT( hex.size() % 2 == 0, "${w}: hex string has odd length", ("w", what) );
      FC_ASSERT( hex.size() / 2 <= max_size, "${w}: too long", ("w", what) );
      FC_ASSERT( std::all_of( hex.begin(), hex.end(), []( char c ) { return std::isxdigit( (unsigned char)c ) != 0; } ),
                 "${w}: not a hex string", ("w", what) );
      vector<char> out( hex.size() / 2 );
      if( !out.empty() )
         FC_ASSERT( fc::from_hex( hex, out.data(), out.size() ) == out.size(), "${w}: invalid hex", ("w", what) );
      return out;
   }

   /// Encryption key for the seed: SHA-512( label || salt || password hash ). A fresh salt is drawn
   /// for every encryption, so key and IV are never reused across saves.
   fc::sha512 seed_encryption_key( const vector<char>& salt, const fc::sha512& checksum )
   {
      fc::sha512::encoder enc;
      enc.write( pq_seed_key_label.data(), pq_seed_key_label.size() );
      enc.write( salt.data(), salt.size() );
      enc.write( checksum.data(), checksum.data_size() );
      return enc.result();
   }

   /// Roles are free-form labels used in key derivation. "recovery" is refused: the recovery
   /// key must never be derived from the master seed (plan section 6.12).
   void validate_role( const string& role )
   {
      FC_ASSERT( !role.empty() && role.size() <= 32, "Role must have 1 to 32 characters" );
      FC_ASSERT( std::all_of( role.begin(), role.end(), []( char c ) {
                    return ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' ) || c == '_' || c == '-'; } ),
                 "Role may only contain a-z, 0-9, '_' and '-'" );
      FC_ASSERT( role != "recovery",
                 "Recovery keys are never derived from the master seed; use pq_generate_recovery_key" );
   }

   pq_key_info make_key_info( const fc::pq::private_key& k, const string& role, uint32_t index )
   {
      pq_key_info info;
      info.scheme     = k.get_scheme();
      info.family     = fc::pq::get_scheme_info( k.get_scheme() ).fam;
      info.role       = role;
      info.index      = index;
      info.public_key = k.get_public_key();
      info.commitment = array_to_hex( k.get_public_key().commitment() );
      return info;
   }

   /// Strict decoding: the whole input must be consumed (no trailing bytes).
   template<typename T>
   T unpack_exact( const vector<char>& packed, const char* what )
   {
      T value;
      fc::datastream<const char*> ds( packed.data(), packed.size() );
      fc::raw::unpack( ds, value );
      FC_ASSERT( ds.remaining() == 0, "${w}: trailing bytes", ("w", what) );
      return value;
   }

   vector<char> message_aad( const chain_id_type& chain_id )
   {
      const string aad = pq_message_aad_label + chain_id.str();
      return vector<char>( aad.begin(), aad.end() );
   }

} // anonymous namespace

namespace detail {

void wallet_api_impl::pq_encrypt_seed()
{
   // Called from encrypt_keys() while unlocked. If no seed is loaded (none created, or the
   // stored one could not be decrypted), the stored ciphertext is left untouched.
   if( is_locked() || !_pq_seed.valid() )
      return;
   pq_plain_seed data = *_pq_seed;
   data.checksum = _checksum;
   vector<char> plain = fc::raw::pack( data );
   const vector<char> salt = random_bytes( pq_seed_salt_size );
   vector<char> cipher = fc::aes_encrypt( seed_encryption_key( salt, _checksum ), plain );
   wipe( plain );
   wipe( data.master_seed );
   _wallet.pq_cipher_seed = salt;
   _wallet.pq_cipher_seed.insert( _wallet.pq_cipher_seed.end(), cipher.begin(), cipher.end() );
}

void wallet_api_impl::pq_decrypt_seed( const fc::sha512& checksum )
{
   pq_wipe_seed();
   if( _wallet.pq_cipher_seed.empty() )
      return;
   try
   {
      FC_ASSERT( _wallet.pq_cipher_seed.size() > pq_seed_salt_size );
      const vector<char> salt( _wallet.pq_cipher_seed.begin(), _wallet.pq_cipher_seed.begin() + pq_seed_salt_size );
      const vector<char> cipher( _wallet.pq_cipher_seed.begin() + pq_seed_salt_size, _wallet.pq_cipher_seed.end() );
      vector<char> plain = fc::aes_decrypt( seed_encryption_key( salt, checksum ), cipher );
      auto data = fc::raw::unpack<pq_plain_seed>( plain );
      wipe( plain );
      FC_ASSERT( data.checksum == checksum );
      FC_ASSERT( data.master_seed.size() >= pq_min_master_seed_size
                 && data.master_seed.size() <= pq_max_master_seed_size );
      _pq_seed = std::move( data );
   }
   catch( const fc::exception& e )
   {
      // Do not lock the user out of the legacy keys because of the new, optional field.
      elog( "The post-quantum master seed in the wallet file could not be decrypted: ${e}",
            ("e", e.to_string()) );
      pq_wipe_seed();
   }
}

void wallet_api_impl::pq_wipe_seed()
{
   if( _pq_seed.valid() )
   {
      wipe( _pq_seed->master_seed );
      wipe( _pq_seed->light_profile_account );
      _pq_seed.reset();
   }
}

const pq_plain_seed& wallet_api_impl::pq_require_seed()const
{
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   FC_ASSERT( _pq_seed.valid(),
              "No post-quantum master seed is loaded. Create one with pq_create_master_seed or "
              "pq_import_master_seed (if the wallet file has one, it could not be decrypted: see the log)" );
   return *_pq_seed;
}

void wallet_api_impl::pq_set_seed( pq_plain_seed seed, bool overwrite )
{
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   FC_ASSERT( overwrite || ( !_pq_seed.valid() && _wallet.pq_cipher_seed.empty() ),
              "The wallet already has a post-quantum master seed. Pass overwrite = true to replace it "
              "(keys derived from the old seed are lost unless you exported it)" );
   pq_wipe_seed();
   seed.checksum = _checksum;
   _pq_seed = std::move( seed );
   save_wallet_file();
}

fc::pq::private_key wallet_api_impl::pq_derive_signing_key( fc::pq::scheme s, const string& role,
                                                            uint32_t index )const
{
   validate_role( role );
   const auto& seed = pq_require_seed();
   if( seed.light_profile )
      FC_ASSERT( s == fc::pq::scheme::ml_dsa_65 && role == "active",
                 "A light-profile (password-derived) seed may only derive the ML-DSA-65 active key; "
                 "owner, witness and memo keys need a random master seed (plan section 6.12)" );
   return fc::pq::private_key::from_seed( s, fc::pq::derive_seed( seed.master_seed, s, role, index ) );
}

fc::pq::hybrid::private_key wallet_api_impl::pq_derive_hybrid_key( const string& role, uint32_t index,
                                                                   bool with_ecdh )const
{
   validate_role( role );
   const auto& seed = pq_require_seed();
   FC_ASSERT( !seed.light_profile, "Encryption keys cannot be derived from a light-profile (password-derived) seed" );
   return fc::pq::hybrid::private_key::derive( seed.master_seed, role, index, with_ecdh );
}

} // namespace detail

// ---------------------------------------------------------------------------------------------
// wallet_api
// ---------------------------------------------------------------------------------------------

void wallet_api::pq_create_master_seed( bool overwrite )const
{
   pq_plain_seed seed;
   seed.master_seed = random_bytes( pq_max_master_seed_size );
   my->pq_set_seed( std::move( seed ), overwrite );
}

string wallet_api::pq_export_master_seed()const
{
   const auto& seed = my->pq_require_seed();
   FC_ASSERT( !seed.light_profile,
              "A light-profile seed is re-derived from the password and account name; there is nothing to export" );
   return to_hex( seed.master_seed );
}

void wallet_api::pq_import_master_seed( const string& seed_hex, bool overwrite )const
{
   pq_plain_seed seed;
   seed.master_seed = from_hex( seed_hex, pq_max_master_seed_size, "Master seed" );
   if( seed.master_seed.size() < pq_min_master_seed_size )
   {
      wipe( seed.master_seed );
      FC_THROW( "The master seed must have at least 32 bytes (64 hex digits)" );
   }
   my->pq_set_seed( std::move( seed ), overwrite );
}

void wallet_api::pq_use_light_profile( const string& account_name, const string& password, bool overwrite )const
{
   FC_ASSERT( graphene::protocol::is_valid_name( account_name ), "Invalid account name" );
   pq_plain_seed seed;
   // Refuses weak passwords (< 80 bits estimated) before running Argon2id (1 GiB, t = 3).
   seed.master_seed           = fc::pq::light_profile_master_seed( password, account_name );
   seed.light_profile         = true;
   seed.light_profile_account = account_name;
   my->pq_set_seed( std::move( seed ), overwrite );
}

pq_key_info wallet_api::pq_get_public_key( fc::pq::scheme scheme, const string& role, uint32_t index )const
{
   return make_key_info( my->pq_derive_signing_key( scheme, role, index ), role, index );
}

vector<pq_key_info> wallet_api::pq_get_dual_family_keys( const string& role, uint32_t index )const
{
   // Algorithm profile of plan section 4.1.
   fc::pq::scheme lattice = fc::pq::scheme::ml_dsa_65;
   fc::pq::scheme hash    = fc::pq::scheme::slh_dsa_sha2_128s;
   if( role == "owner" )
   {
      lattice = fc::pq::scheme::ml_dsa_87;
      hash    = fc::pq::scheme::slh_dsa_sha2_192s;
   }
   else if( role == "witness" )
      hash = fc::pq::scheme::slh_dsa_sha2_128f;
   vector<pq_key_info> result;
   result.push_back( pq_get_public_key( lattice, role, index ) );
   result.push_back( pq_get_public_key( hash, role, index ) );
   return result;
}

pq_recovery_key_info wallet_api::pq_generate_recovery_key()const
{
   // Generated independently of the master seed and never stored (plan sections 6.2, 6.12).
   pq_recovery_key_info info;
   vector<char> seed_bytes = random_bytes( fc::pq::seed_type::data_size() );
   fc::pq::seed_type seed;
   std::copy( seed_bytes.begin(), seed_bytes.end(), seed.data() );
   wipe( seed_bytes );
   const auto key  = fc::pq::private_key::from_seed( info.scheme, seed );
   const auto salt = random_bytes( pq_seed_salt_size );
   info.recovery_seed       = fc::to_hex( seed.data(), seed.data_size() );
   info.public_key          = key.get_public_key();
   info.salt                = to_hex( salt );
   info.recovery_commitment = array_to_hex( fc::pq::recovery_commitment( key.get_public_key(), salt ) );
   info.warning = "Write the recovery seed and salt down offline and keep them away from this computer. "
                  "They are not stored in the wallet. Never enter the recovery seed during normal use: "
                  "any such request is phishing. Only the recovery commitment is ever published.";
   return info;
}

fc::pq::signature wallet_api::pq_sign_digest( fc::pq::scheme scheme, const string& role, uint32_t index,
                                              const fc::sha256& digest )const
{
   return my->pq_derive_signing_key( scheme, role, index ).sign( digest );
}

bool wallet_api::pq_verify_signature( const fc::pq::public_key& key, const fc::sha256& digest,
                                      const fc::pq::signature& signature )const
{
   if( !key.valid() || !signature.valid() || key.get_scheme() != signature.get_scheme() )
      return false;
   return key.verify( digest, signature );
}

pq_hybrid_key_info wallet_api::pq_get_hybrid_public_key( const string& role, uint32_t index, bool with_ecdh )const
{
   const auto pub = my->pq_derive_hybrid_key( role, index, with_ecdh ).get_public_key();
   pq_hybrid_key_info info;
   info.role       = role;
   info.index      = index;
   info.with_ecdh  = with_ecdh;
   info.public_key = to_hex( fc::raw::pack( pub ) );
   const auto c    = pub.commitment();
   info.commitment = fc::to_hex( c.data(), c.data_size() );
   return info;
}

string wallet_api::pq_encrypt_message( const string& recipient_public_key, const string& message )const
{
   const auto recipient = unpack_exact<fc::pq::hybrid::public_key>(
         from_hex( recipient_public_key, 4096, "Recipient public key" ), "Recipient public key" );
   const vector<char> plain( message.begin(), message.end() );
   const auto sealed = fc::pq::hybrid::seal( recipient, plain, message_aad( my->_wallet.chain_id ) );
   return to_hex( fc::raw::pack( sealed ) );
}

string wallet_api::pq_decrypt_message( const string& role, uint32_t index, const string& sealed_message )const
{
   const auto sealed = unpack_exact<fc::pq::hybrid::sealed_message>(
         from_hex( sealed_message, 1024 * 1024, "Sealed message" ), "Sealed message" );
   const bool with_ecdh = std::any_of( sealed.kem_ciphertexts.begin(), sealed.kem_ciphertexts.end(),
                                       []( const fc::pq::hybrid::component_ciphertext& c ) {
                                          return c.id == fc::pq::hybrid::component::ecdh_secp256k1; } );
   const auto key = my->pq_derive_hybrid_key( role, index, with_ecdh );
   vector<char> plain = fc::pq::hybrid::open( key, sealed, message_aad( my->_wallet.chain_id ) );
   string result( plain.begin(), plain.end() );
   wipe( plain );
   return result;
}

namespace {
   struct add_to_fee
   {
      typedef void result_type;
      share_type amount;
      template<typename Op>
      void operator()( Op& op )const
      {
         FC_ASSERT( op.fee.asset_id == asset_id_type(),
                    "The post-quantum signature fee is added to the first operation's fee, which must be in the core asset" );
         op.fee.amount += amount;
      }
   };
}

signed_transaction wallet_api::pq_set_dual_family_authority( const string& account, const string& role, uint32_t index,
                                                             bool broadcast )const
{
   FC_ASSERT( role == "active" || role == "owner", "role must be active or owner" );
   const auto keys = pq_get_dual_family_keys( role, index );
   authority auth( 2, pq_commitment_key( keys[0].public_key ), 1, pq_commitment_key( keys[1].public_key ), 1 );

   account_update_operation op;
   op.account = my->get_account( account ).get_id();
   if( role == "active" )
      op.active = auth;
   else
      op.owner = auth;

   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
}

signed_transaction_v2 wallet_api::pq_sign_transaction_v2( transaction tx, const string& role, uint32_t index,
                                                          bool broadcast )const
{
   FC_ASSERT( !tx.operations.empty(), "No operations" );
   const auto keys = pq_get_dual_family_keys( role, index );
   const auto params = my->_remote_db->get_global_properties().parameters;
   const auto dyn = my->_remote_db->get_dynamic_global_properties();
   if( tx.ref_block_num == 0 && tx.ref_block_prefix == 0 )
      tx.set_reference_block( dyn.head_block_id );
   if( tx.expiration == fc::time_point_sec() )
      tx.set_expiration( dyn.time + fc::seconds( 30 ) );

   // PQ-A section 7: the signature fee goes on top of the first operation's fee
   if( params.extensions.value.pq_options.valid() )
   {
      std::map<fc::pq::scheme, uint32_t> per_scheme;
      ++per_scheme[ keys[0].scheme ];
      ++per_scheme[ keys[1].scheme ];
      const share_type fee = pq_signature_fee( per_scheme, params.extensions.value.pq_options->signature_fees );
      if( fee > 0 )
         tx.operations.front().visit( add_to_fee{ fee } );
   }
   tx.validate();

   signed_transaction_v2 result( tx );
   const auto chain_id = my->_chain_id;
   for( const auto& k : keys )
      result.sign( my->pq_derive_signing_key( k.scheme, role, index ), chain_id );

   if( broadcast )
      my->_remote_net_broadcast->broadcast_transaction_v2( result );
   return result;
}

signed_transaction_v2 wallet_api::pq_sign_builder_transaction_v2( transaction_handle_type handle, const string& role,
                                                                  uint32_t index, bool broadcast )const
{
   return pq_sign_transaction_v2( preview_builder_transaction( handle ), role, index, broadcast );
}

transaction_id_type wallet_api::broadcast_transaction_v2( const signed_transaction_v2& tx )const
{
   my->_remote_net_broadcast->broadcast_transaction_v2( tx );
   return tx.id();
}

vector<pending_authority_change_object> wallet_api::pq_get_pending_changes( const string& account )const
{
   return my->_remote_db->get_pending_authority_changes( account );
}

pq_feed_readiness wallet_api::pq_get_feed_producer_readiness( const string& asset_symbol )const
{
   return my->_remote_db->get_pq_feed_producer_readiness( asset_symbol );
}

pq_governance_readiness wallet_api::pq_get_governance_readiness()const
{
   return my->_remote_db->get_pq_governance_readiness();
}

signed_transaction wallet_api::pq_set_witness_signing_keys( const string& witness_account, uint32_t index,
                                                            bool broadcast )
{ try {
   const witness_object w = get_witness( witness_account );
   witness_update_pq_keys_operation op;
   op.witness = w.get_id();
   op.witness_account = w.witness_account;
   for( const auto& k : pq_get_dual_family_keys( "witness", index ) )
      op.pq_signing_keys.insert( pq_commitment_key( k.public_key ) );
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (witness_account)(index)(broadcast) ) }

vector<string> wallet_api::pq_get_witness_key_config( uint32_t index )const
{
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   vector<string> result;
   for( const auto s : { fc::pq::scheme::ml_dsa_65, fc::pq::scheme::slh_dsa_sha2_128f } )
   {
      const auto& seed = my->pq_require_seed();
      FC_ASSERT( !seed.light_profile, "Witness keys need a random master seed" );
      const auto key_seed = fc::pq::derive_seed( seed.master_seed, s, "witness", index );
      result.push_back( std::string( "pq-private-key = [\"" ) + fc::pq::get_scheme_info( s ).name + "\",\""
                        + key_seed.str() + "\"]" );
   }
   return result;
}

signed_transaction wallet_api::pq_set_memo_key( const string& account, uint32_t index, bool with_ecdh,
                                                bool broadcast )
{ try {
   const account_object acct = my->get_account( account );
   account_update_operation op;
   op.account = acct.get_id();
   op.new_options = acct.options;
   op.new_options->extensions.value.memo_pq_key = my->pq_derive_hybrid_key( "memo", index, with_ecdh ).get_public_key();
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(index)(with_ecdh)(broadcast) ) }

signed_transaction wallet_api::pq_transfer( const string& from, const string& to, const string& amount,
                                            const string& asset_symbol, const string& memo, bool broadcast )
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   FC_ASSERT( !memo.empty(), "pq_transfer needs a memo; use transfer without one" );
   const auto asset_obj = my->get_asset( asset_symbol );
   const account_object from_account = my->get_account( from );
   const account_object to_account = my->get_account( to );
   const auto& to_key = to_account.options.extensions.value.memo_pq_key;
   FC_ASSERT( to_key.valid(), "${to} has no memo_pq_key", ("to", to) );

   transfer_operation op;
   op.from = from_account.get_id();
   op.to = to_account.get_id();
   op.amount = asset_obj.amount_from_string( amount );
   op.extensions.value.memo_v2 = seal_memo_v2( my->_wallet.chain_id,
                                               from_account.options.extensions.value.memo_pq_key, *to_key, memo );
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (from)(to)(amount)(asset_symbol)(broadcast) ) }

namespace {
   /// memo_v2 from @p from to the memo_pq_key of @p to
   memo_data_v2 seal_to_account( const chain_id_type& chain_id, const account_object& from,
                                 const account_object& to, const string& memo )
   {
      FC_ASSERT( !memo.empty(), "A memo v2 needs a memo text" );
      const auto& to_key = to.options.extensions.value.memo_pq_key;
      FC_ASSERT( to_key.valid(), "${to} has no memo_pq_key", ("to", to.name) );
      return seal_memo_v2( chain_id, from.options.extensions.value.memo_pq_key, *to_key, memo );
   }
}

signed_transaction wallet_api::pq_issue_asset( const string& to_account, const string& amount, const string& symbol,
                                               const string& memo, bool broadcast )
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   const auto asset_obj = my->get_asset( symbol );
   const account_object issuer = my->get_account( asset_obj.issuer );
   const account_object to = my->get_account( to_account );
   asset_issue_operation op;
   op.issuer = asset_obj.issuer;
   op.asset_to_issue = asset_obj.amount_from_string( amount );
   op.issue_to_account = to.get_id();
   op.extensions.value.memo_v2 = seal_to_account( my->_wallet.chain_id, issuer, to, memo );
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (to_account)(amount)(symbol)(broadcast) ) }

signed_transaction wallet_api::pq_htlc_create( const string& source, const string& destination, const string& amount,
                                               const string& asset_symbol, const string& hash_algorithm,
                                               const string& preimage_hash, uint32_t preimage_size,
                                               uint32_t claim_period_seconds, const string& memo, bool broadcast )
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   const auto asset_obj = my->get_asset( asset_symbol );
   const account_object from = my->get_account( source );
   const account_object to = my->get_account( destination );
   htlc_create_operation op;
   op.from = from.get_id();
   op.to = to.get_id();
   op.amount = asset_obj.amount_from_string( amount );
   op.claim_period_seconds = claim_period_seconds;
   op.preimage_hash = my->do_hash( hash_algorithm, preimage_hash );
   op.preimage_size = preimage_size;
   op.extensions.value.memo_v2 = seal_to_account( my->_wallet.chain_id, from, to, memo );
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (source)(destination)(amount)(asset_symbol)(hash_algorithm)(preimage_hash)
                          (preimage_size)(claim_period_seconds)(broadcast) ) }

string wallet_api::pq_read_memo( const memo_data_v2& memo, uint32_t index )const
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   for( const bool with_ecdh : { true, false } )
   {
      const auto key = my->pq_derive_hybrid_key( "memo", index, with_ecdh );
      if( key.get_public_key().commitment() == memo.to )
         return open_memo_v2( my->_wallet.chain_id, key, memo );
   }
   FC_THROW( "The memo is not for memo key ${i} of this wallet", ("i", index) );
} FC_CAPTURE_AND_RETHROW( (index) ) }

signed_transaction wallet_api::pq_set_recovery_commitment( const string& account, const string& commitment,
                                                           bool broadcast )
{ try {
   account_update_operation op;
   op.account = my->get_account( account ).get_id();
   pq_recovery_commitment_type c;   // all zero clears
   if( !commitment.empty() )
   {
      const auto bytes = from_hex( commitment, c.data_size(), "recovery commitment" );
      FC_ASSERT( bytes.size() == c.data_size(), "A recovery commitment has 64 bytes" );
      std::copy( bytes.begin(), bytes.end(), c.data() );
      FC_ASSERT( is_set( c ), "An all-zero recovery commitment is not allowed" );
   }
   op.extensions.value.recovery_commitment = c;
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(commitment)(broadcast) ) }

signed_transaction wallet_api::pq_confirm_recovery_commitment( const string& account, bool broadcast )
{ try {
   recovery_commitment_confirm_operation op;
   op.account = my->get_account( account ).get_id();
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(broadcast) ) }

namespace {
   fc::pq::private_key recovery_key_from_seed( string& recovery_seed )
   {
      fc::pq::seed_type seed;
      vector<char> bytes = from_hex( recovery_seed, seed.data_size(), "recovery seed" );
      wipe( recovery_seed );
      FC_ASSERT( bytes.size() == seed.data_size(), "A recovery seed has ${n} bytes", ("n", seed.data_size()) );
      std::copy( bytes.begin(), bytes.end(), seed.data() );
      wipe( bytes );
      auto key = fc::pq::private_key::from_seed( fc::pq::scheme::slh_dsa_shake_256s, seed );
      std::fill( seed.data(), seed.data() + seed.data_size(), 0 );
      return key;
   }

   fc::sha256 recovery_salt_from_hex( const string& salt )
   {
      fc::sha256 result;
      const auto bytes = from_hex( salt, result.data_size(), "salt" );
      FC_ASSERT( bytes.size() == result.data_size(), "A salt has 32 bytes" );
      std::copy( bytes.begin(), bytes.end(), result.data() );
      return result;
   }
}

/// BSIP PQ-D: a v2 transaction signed by the fee payer's single active ECDSA key and the recovery key
signed_transaction_v2 detail::wallet_api_impl::pq_sign_with_recovery_key( transaction trx,
      const account_object& fee_payer, const fc::pq::private_key& recovery_key, bool broadcast )
{
   signed_transaction tx( trx );
   const auto params = _remote_db->get_global_properties().parameters;
   const auto dyn = _remote_db->get_dynamic_global_properties();
   set_operation_fees( tx, params.get_current_fees() );
   if( params.extensions.value.pq_options.valid() )
   {
      std::map<fc::pq::scheme, uint32_t> per_scheme;
      ++per_scheme[ fc::pq::scheme::slh_dsa_shake_256s ];
      const share_type fee = pq_signature_fee( per_scheme, params.extensions.value.pq_options->signature_fees );
      if( fee > 0 )
         tx.operations.front().visit( add_to_fee{ fee } );
   }
   tx.set_reference_block( dyn.head_block_id );
   tx.set_expiration( dyn.time + fc::seconds( 30 ) );
   tx.validate();

   signed_transaction_v2 result( static_cast<const transaction&>( tx ) );
   result.sign( get_private_key_for_account( fee_payer ), _chain_id );
   result.sign( recovery_key, _chain_id );
   if( broadcast )
      _remote_net_broadcast->broadcast_transaction_v2( result );
   return result;
}

signed_transaction_v2 wallet_api::pq_recover_account( const string& fee_payer, const string& account,
      string recovery_seed, const string& salt, const public_key_type& new_owner_key,
      const public_key_type& new_active_key, bool broadcast )
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   const auto key = recovery_key_from_seed( recovery_seed );
   const auto payer = my->get_account( fee_payer );
   account_recovery_operation op;
   op.fee_paying_account = payer.get_id();
   op.account = my->get_account( account ).get_id();
   op.new_owner = authority( 1, new_owner_key, 1 );
   op.new_active = authority( 1, new_active_key, 1 );
   op.recovery_key = key.get_public_key();
   op.salt = recovery_salt_from_hex( salt );
   transaction tx;
   tx.operations.push_back( op );
   return my->pq_sign_with_recovery_key( tx, payer, key, broadcast );
} FC_CAPTURE_AND_RETHROW( (fee_payer)(account)(new_owner_key)(new_active_key)(broadcast) ) }

signed_transaction_v2 wallet_api::pq_withdraw_recovery( const string& fee_payer, const string& account,
      string recovery_seed, const string& salt, bool broadcast )
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   const auto key = recovery_key_from_seed( recovery_seed );
   const auto payer = my->get_account( fee_payer );
   recovery_withdraw_operation op;
   op.fee_paying_account = payer.get_id();
   op.account = my->get_account( account ).get_id();
   op.recovery_key = key.get_public_key();
   op.salt = recovery_salt_from_hex( salt );
   transaction tx;
   tx.operations.push_back( op );
   return my->pq_sign_with_recovery_key( tx, payer, key, broadcast );
} FC_CAPTURE_AND_RETHROW( (fee_payer)(account)(broadcast) ) }

signed_transaction wallet_api::pq_contest_recovery( const string& account, bool withdraw_contest, bool broadcast )
{ try {
   recovery_contest_operation op;
   op.account = my->get_account( account ).get_id();
   op.withdraw_contest = withdraw_contest;
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(withdraw_contest)(broadcast) ) }

signed_transaction wallet_api::pq_set_guardians( const string& account, uint16_t threshold,
                                                 const vector<string>& guardians, bool broadcast )
{ try {
   account_update_operation op;
   op.account = my->get_account( account ).get_id();
   pq_guardians_type g;
   g.threshold = threshold;
   for( const auto& name : guardians )
      g.accounts.insert( my->get_account( name ).get_id() );
   op.extensions.value.guardians = g;
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(threshold)(guardians)(broadcast) ) }

signed_transaction wallet_api::pq_resolve_dispute( const string& guardian, const string& account,
                                                   bool accept_recovery, bool broadcast )
{ try {
   dispute_resolve_operation op;
   op.guardian = my->get_account( guardian ).get_id();
   op.account = my->get_account( account ).get_id();
   op.accept_recovery = accept_recovery;
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (guardian)(account)(accept_recovery)(broadcast) ) }

signed_transaction_v2 wallet_api::pq_recovery_key_pending_change( const string& fee_payer, const string& account,
      pending_authority_change_id_type change, bool cancel, string recovery_seed, const string& salt, bool broadcast )
{ try {
   FC_ASSERT( !is_locked(), "The wallet must be unlocked" );
   const auto key = recovery_key_from_seed( recovery_seed );
   const auto payer = my->get_account( fee_payer );
   pending_change_recovery_operation op;
   op.fee_paying_account = payer.get_id();
   op.account = my->get_account( account ).get_id();
   op.change = change;
   op.cancel = cancel;
   op.recovery_key = key.get_public_key();
   op.salt = recovery_salt_from_hex( salt );
   transaction tx;
   tx.operations.push_back( op );
   return my->pq_sign_with_recovery_key( tx, payer, key, broadcast );
} FC_CAPTURE_AND_RETHROW( (fee_payer)(account)(change)(cancel)(broadcast) ) }

namespace {
   signed_transaction sign_single( detail::wallet_api_impl& my, const operation& op, bool broadcast )
   {
      signed_transaction tx;
      tx.operations.push_back( op );
      my.set_operation_fees( tx, my._remote_db->get_global_properties().parameters.get_current_fees() );
      tx.validate();
      return my.sign_transaction( tx, broadcast );
   }
}

signed_transaction wallet_api::pq_set_sentinels( const string& account, const vector<string>& sentinels,
                                                 bool broadcast )
{ try {
   account_update_operation op;
   op.account = my->get_account( account ).get_id();
   flat_set<account_id_type> s;
   for( const auto& name : sentinels )
      s.insert( my->get_account( name ).get_id() );
   op.extensions.value.sentinels = s;
   return sign_single( *my, op, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(sentinels)(broadcast) ) }

signed_transaction wallet_api::pq_sentinel_cancel( const string& sentinel, const string& account,
                                                   pending_authority_change_id_type change, bool broadcast )
{ try {
   sentinel_cancel_operation op;
   op.sentinel = my->get_account( sentinel ).get_id();
   op.account = my->get_account( account ).get_id();
   op.change = change;
   return sign_single( *my, op, broadcast );
} FC_CAPTURE_AND_RETHROW( (sentinel)(account)(change)(broadcast) ) }

signed_transaction wallet_api::pq_sentinel_freeze( const string& sentinel, const string& account, bool broadcast )
{ try {
   sentinel_freeze_operation op;
   op.sentinel = my->get_account( sentinel ).get_id();
   op.account = my->get_account( account ).get_id();
   return sign_single( *my, op, broadcast );
} FC_CAPTURE_AND_RETHROW( (sentinel)(account)(broadcast) ) }

signed_transaction wallet_api::pq_confirm_sentinel_freeze( const string& account, bool lift, bool broadcast )
{ try {
   sentinel_freeze_confirm_operation op;
   op.account = my->get_account( account ).get_id();
   op.lift = lift;
   return sign_single( *my, op, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(lift)(broadcast) ) }

signed_transaction wallet_api::pq_set_vault( const string& account, uint32_t delay, bool broadcast )
{ try {
   account_update_operation op;
   op.account = my->get_account( account ).get_id();
   op.extensions.value.vault_delay = delay;
   return sign_single( *my, op, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(delay)(broadcast) ) }

signed_transaction wallet_api::pq_cancel_pending_change( const string& account,
                                                         pending_authority_change_id_type change, bool broadcast )
{ try {
   pending_change_cancel_operation op;
   op.account = my->get_account( account ).get_id();
   op.change = change;
   signed_transaction tx;
   tx.operations.push_back( op );
   my->set_operation_fees( tx, my->_remote_db->get_global_properties().parameters.get_current_fees() );
   tx.validate();
   return my->sign_transaction( tx, broadcast );
} FC_CAPTURE_AND_RETHROW( (account)(change)(broadcast) ) }

} } // graphene::wallet
