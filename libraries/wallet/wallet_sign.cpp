/*
 * Copyright (c) 2017 Cryptonomex, Inc., and contributors.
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

#include <fc/crypto/aes.hpp>
#include <fc/crypto/aes_gcm.hpp>
#include <fc/crypto/argon2id.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/hex.hpp>
#include <cstring>
#include <array>
#include <fc/crypto/hex.hpp>

#include "wallet_api_impl.hpp"
#include <graphene/wallet/wallet.hpp>
#include <graphene/protocol/pq_memo.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <fc/crypto/pq_types.hpp>

/***
 * These methods handle signing and keys
 */

namespace graphene { namespace wallet { namespace detail {

using graphene::utilities::wif_to_key;

   string address_to_shorthash( const graphene::protocol::address& addr )
   {
      uint32_t x = addr.addr._hash[0].value();
      static const char hd[] = "0123456789abcdef";
      string result;

      result += hd[(x >> 0x1c) & 0x0f];
      result += hd[(x >> 0x18) & 0x0f];
      result += hd[(x >> 0x14) & 0x0f];
      result += hd[(x >> 0x10) & 0x0f];
      result += hd[(x >> 0x0c) & 0x0f];
      result += hd[(x >> 0x08) & 0x0f];
      result += hd[(x >> 0x04) & 0x0f];
      result += hd[(x       ) & 0x0f];

      return result;
   }

   fc::ecc::private_key derive_private_key( const std::string& prefix_string, int sequence_number )
   {
      std::string sequence_string = std::to_string(sequence_number);
      fc::sha512 h = fc::sha512::hash(prefix_string + " " + sequence_string);
      fc::ecc::private_key derived_key = fc::ecc::private_key::regenerate(fc::sha256::hash(h));
      return derived_key;
   }

   string normalize_brain_key( string s )
   {
      size_t i = 0, n = s.length();
      std::string result;
      char c;
      result.reserve( n );
      bool preceded_by_whitespace = false;
      bool non_empty = false;
      while( i < n )
      {
         c = s[i++];
         switch( c )
         {
         case ' ':  case '\t': case '\r': case '\n': case '\v': case '\f':
            preceded_by_whitespace = true;
            continue;

         case 'a': c = 'A'; break;
         case 'b': c = 'B'; break;
         case 'c': c = 'C'; break;
         case 'd': c = 'D'; break;
         case 'e': c = 'E'; break;
         case 'f': c = 'F'; break;
         case 'g': c = 'G'; break;
         case 'h': c = 'H'; break;
         case 'i': c = 'I'; break;
         case 'j': c = 'J'; break;
         case 'k': c = 'K'; break;
         case 'l': c = 'L'; break;
         case 'm': c = 'M'; break;
         case 'n': c = 'N'; break;
         case 'o': c = 'O'; break;
         case 'p': c = 'P'; break;
         case 'q': c = 'Q'; break;
         case 'r': c = 'R'; break;
         case 's': c = 'S'; break;
         case 't': c = 'T'; break;
         case 'u': c = 'U'; break;
         case 'v': c = 'V'; break;
         case 'w': c = 'W'; break;
         case 'x': c = 'X'; break;
         case 'y': c = 'Y'; break;
         case 'z': c = 'Z'; break;
         default:
            break;
         }
         if( preceded_by_whitespace && non_empty )
            result.push_back(' ');
         result.push_back(c);
         preceded_by_whitespace = false;
         non_empty = true;
      }
      return result;
   }

   void wallet_api_impl::encrypt_keys()
   {
      if( !is_locked() )
      {
         // R14-04 / A3 I3: seal the classical and PQ key maps together in one
         // AES-256-GCM blob. _checksum holds the 32-byte key-encryption key
         // derived from the user password by unlock()/set_password(); lock()
         // zeroes it. Nothing PQ-related is written outside this blob.
         if( !_wallet.seal_key_account )
            _wallet.seal_key_account = get_salt_account_name();

         plain_keys_v2 data;
         data.keys = _keys;
         data.pq_private_keys = _pq_keys;
         data.pq_memo_keys = _pq_memo_keys;

         // Checksum over the key maps with the checksum field zeroed, so the
         // value is not self-referential.
         auto body = fc::raw::pack(data);
         data.checksum = fc::sha256::hash(body.data(), static_cast<uint32_t>(body.size()));

         auto plain_txt = fc::raw::pack(data);

         std::array<unsigned char, 32> key_arr{};
         std::memcpy( key_arr.data(), _checksum.data(), 32 );

         // Encrypt with AES-256-GCM
         fc::aes_gcm_sealed_box box = fc::aes_256_gcm_seal( key_arr, plain_txt );

         // Serialize sealed box: nonce || ciphertext || tag
         std::vector<char> sealed;
         sealed.reserve( box.nonce.size() + box.ciphertext.size() + box.tag.size() );
         sealed.insert( sealed.end(), box.nonce.begin(), box.nonce.end() );
         sealed.insert( sealed.end(), box.ciphertext.begin(), box.ciphertext.end() );
         sealed.insert( sealed.end(), box.tag.begin(), box.tag.end() );
         _wallet.cipher_keys = sealed;

         // N3: zeroize the packed plaintext and key material now sealed into the blob.
         for( auto& kv : data.keys )
            explicit_bzero( (void*)kv.second.data(), kv.second.size() );
         for( auto& kv : data.pq_private_keys )
            explicit_bzero( (void*)kv.second.data(), kv.second.size() );
         for( auto& kv : data.pq_memo_keys )
            explicit_bzero( (void*)kv.second.data(), kv.second.size() );
         data.keys.clear();
         data.pq_private_keys.clear();
         data.pq_memo_keys.clear();
         data.checksum = fc::sha256();
         explicit_bzero( body.data(), body.size() );
         body.clear();
         explicit_bzero( plain_txt.data(), plain_txt.size() );
         plain_txt.clear();
         explicit_bzero( key_arr.data(), key_arr.size() );
      }
   }

   memo_data wallet_api_impl::sign_memo(string from, string to, string memo)
   {
      FC_ASSERT( !self.is_locked() );

      memo_data md = memo_data();

      // get account memo key, if that fails, try a pubkey
      try {
         account_object from_account = get_account(from);
         md.from = from_account.options.memo_key;
      } catch (const fc::exception&) {
         // check if the string itself is a pubkey, if not, consider it as a label
         try {
            md.from = public_key_type( from );
         } catch (const fc::exception&) {
            md.from = self.get_public_key( from );
         }
      }
      // same as above, for destination key
      try {
         account_object to_account = get_account(to);
         md.to = to_account.options.memo_key;
      } catch (const fc::exception&) {
         // check if the string itself is a pubkey, if not, consider it as a label
         try {
            md.to = public_key_type( to );
         } catch (const fc::exception&) {
            md.to = self.get_public_key( to );
         }
      }

      // try to get private key of from and sign, if that fails, try to sign with to
      try {
         md.set_message(get_private_key(md.from), static_cast<fc::ecc::public_key>(md.to), memo);
      } catch (const fc::exception&) {
         std::swap( md.from, md.to );
         md.set_message(get_private_key(md.from), static_cast<fc::ecc::public_key>(md.to), memo);
         std::swap( md.from, md.to );
      }
      return md;
   }

   string wallet_api_impl::read_memo(const memo_data& md)
   {
      FC_ASSERT(!is_locked());
      std::string clear_text;

      const memo_data *memo = &md;

      try {
         FC_ASSERT( _keys.count(memo->to) > 0 || _keys.count(memo->from) > 0,
                    "Memo is encrypted to a key ${to} or ${from} not in this wallet.",
                    ("to", memo->to)("from",memo->from) );
         if( _keys.count(memo->to) > 0 ) {
            auto my_key = wif_to_key(_keys.at(memo->to));
            FC_ASSERT(my_key, "Unable to recover private key to decrypt memo. Wallet may be corrupted.");
            clear_text = memo->get_message(*my_key, static_cast<fc::ecc::public_key>(memo->from));
         } else {
            auto my_key = wif_to_key(_keys.at(memo->from));
            FC_ASSERT(my_key, "Unable to recover private key to decrypt memo. Wallet may be corrupted.");
            clear_text = memo->get_message(*my_key, static_cast<fc::ecc::public_key>(memo->to));
         }
      } catch (const fc::exception& e) {
         elog("Error when decrypting memo: ${e}", ("e", e.to_detail_string()));
      }

      return clear_text;
   }

   //------------------------------------------------------------------------------
   // Post-Quantum Memo Functions (BTS-PQ-1)
   //------------------------------------------------------------------------------

   memo_data wallet_api_impl::sign_memo_pq(string from, string to, string memo)
   {
      FC_ASSERT( !self.is_locked() );

      // Arena R4-PM-02: PQ memos are only valid when PQ serialization is active.
      // Before activation, the gated pq_ciphertext field emits zero bytes,
      // which would lose the memo text forever.
      const auto& params = get_global_properties().parameters;
      FC_ASSERT( params.get_pq_serialization_active(),
                 "PQ memos are only supported when PQ serialization is active. "
                 "Use classical memos before PQ activation." );

      memo_data md = memo_data();

      // Get sender's PQ memo key (must have one)
      account_object from_account = get_account(from);
      FC_ASSERT( from_account.options.pq_memo_key.value.valid(),
                 "Sender account ${a} does not have a PQ memo key. Cannot create PQ memo.",
                 ("a", from) );

      // Get recipient's PQ memo key (must have one published)
      account_object to_account = get_account(to);
      FC_ASSERT( to_account.options.pq_memo_key.value.valid(),
                 "Recipient account ${a} does not have a PQ memo key. Cannot create PQ memo.",
                 ("a", to) );

      // The plaintext is the memo string.
      std::vector<char> plaintext( memo.begin(), memo.end() );

      // Get recipient's ML-KEM encapsulation key from their PQ memo key.
      const auto& recipient_pq_key = *to_account.options.pq_memo_key.value;
      FC_ASSERT( recipient_pq_key.data().size() == fc::ML_KEM_1024_ENCAP_KEY_SIZE,
                 "Recipient's PQ memo key must be an ML-KEM-1024 encapsulation key (1568 bytes)" );
      fc::mlkem_encapsulation_key recipient_ek( recipient_pq_key.data() );

      // Encrypt using the canonical PQ memo format (ML-KEM-1024 + AES-256-GCM).
      // Fail-closed: any failure throws.
      graphene::protocol::pq_memo_envelope env =
         graphene::protocol::pq_memo_encrypt( recipient_ek, plaintext );

      // Store the canonical flat payload shared with the JS/Python SDKs.
      md.pq_ciphertext.value = env.serialize();

      // Classical fields are left empty/zero for PQ-only memos.
      md.nonce = 0;
      md.message.clear();

      // Store sender local plaintext copy (sender-read asymmetry mitigation),
      // keyed by the unique KEM ciphertext of this memo.
      fc::sha256 memo_key = fc::sha256::hash( env.kem_ct.data(), env.kem_ct.size() );
      self.my->_wallet.local_memo_store[ std::make_pair( to_account.get_id(), memo_key ) ] = memo;

      return md;
   }

   string wallet_api_impl::read_memo_pq( const memo_data& md, const string& account_name )
   {
      FC_ASSERT(!is_locked());

      // Check if PQ ciphertext is present
      FC_ASSERT( !md.pq_ciphertext.value.empty(),
                 "Memo does not contain PQ ciphertext. Use read_memo() for classical memos." );

      // Parse the canonical flat PQ memo payload.
      graphene::protocol::pq_memo_envelope env =
         graphene::protocol::pq_memo_envelope::parse( md.pq_ciphertext.value );

      // Sender-read asymmetry mitigation: the sender keeps a local plaintext copy
      // keyed by (account_id, sha256(kem_ct)). When the caller's account is known,
      // match on the complete pair so a memo sent to another account with the same
      // KEM-ciphertext hash cannot leak its plaintext.
      fc::sha256 memo_key = fc::sha256::hash( env.kem_ct.data(), env.kem_ct.size() );
      if( !account_name.empty() )
      {
         try
         {
            account_id_type account_id = get_account( account_name ).get_id();
            auto it = _wallet.local_memo_store.find( std::make_pair( account_id, memo_key ) );
            if( it != _wallet.local_memo_store.end() )
               return it->second;
         }
         catch( const fc::exception& )
         {
            // Unknown account: fall through to decryption-key attempt below.
         }
      }
      else
      {
         // Backward-compatible path: match on memo_key only (pre-fix behavior).
         for( const auto& [key, plaintext] : _wallet.local_memo_store )
         {
            if( key.second == memo_key )
               return plaintext;
         }
      }

      // Try each imported PQ memo decapsulation key. A wrong key yields a GCM
      // authentication failure; only a key whose derived plaintext authenticates wins.
      for( const auto& [memo_pub, dk_hex] : _pq_memo_keys )
      {
         try
         {
            std::vector<char> dk_data( dk_hex.size() / 2 );
            fc::from_hex( dk_hex, dk_data.data(), dk_data.size() );
            if( dk_data.size() != fc::ML_KEM_1024_DECAP_KEY_SIZE )
               continue;
            fc::mlkem_decapsulation_key dk = fc::mlkem_decapsulation_key::from_data( dk_data );
            fc::mlkem_encapsulation_key ek = dk.public_key();
            std::vector<char> plaintext =
               graphene::protocol::pq_memo_decrypt( dk, ek, env );
            return std::string( plaintext.begin(), plaintext.end() );
         }
         catch( const fc::exception& )
         {
            // Wrong key or corrupted ciphertext; try the next key.
         }
      }

      FC_THROW_EXCEPTION( fc::exception,
                         "PQ memo decryption failed: no wallet PQ memo key authenticates "
                         "this memo. Import the recipient ML-KEM-1024 decapsulation key "
                         "with import_pq_memo_key()." );

      return "";
   }

   signed_message wallet_api_impl::sign_message(string signer, string message)
   {
      FC_ASSERT( !self.is_locked() );

      const account_object from_account = get_account(signer);
      auto dynamic_props = get_dynamic_global_properties();

      signed_message msg;
      msg.message = message;
      msg.meta.account = from_account.name;
      msg.meta.memo_key = from_account.options.memo_key;
      msg.meta.block = dynamic_props.head_block_number;
      msg.meta.time = dynamic_props.time.to_iso_string() + "Z";
      msg.signature = get_private_key( from_account.options.memo_key ).sign_compact( msg.digest() );
      return msg;
   }

   bool wallet_api_impl::verify_message( const string& message, const string& account, int32_t block,
                                          const string& msg_time, const fc::ecc::compact_signature& sig )
   {
      const account_object from_account = get_account( account );

      signed_message msg;
      msg.message = message;
      msg.meta.account = from_account.name;
      msg.meta.memo_key = from_account.options.memo_key;
      msg.meta.block = block;
      msg.meta.time = msg_time;
      msg.signature = sig;

      return verify_signed_message( msg );
   }

   bool wallet_api_impl::verify_signed_message( const signed_message& message )
   {
      if( !message.signature.valid() ) return false;

      const account_object from_account = get_account( message.meta.account );

      const fc::ecc::public_key signer( *message.signature, message.digest() );
      if( !( message.meta.memo_key == public_key_type(signer) ) ) return false;
      FC_ASSERT( from_account.options.memo_key == public_key_type(signer),
                  "Message was signed by contained key, but it doesn't belong to the contained account!" );

      return true;
   }

   /* meta contains lines of the form "key=value".
    * Returns the value for the corresponding key, throws if key is not present. */
   static string meta_extract( const string& meta, const string& key )
   {
      FC_ASSERT( meta.size() > key.size(), "Key '${k}' not found!", ("k",key) );
      size_t start;
      if( meta.substr( 0, key.size() ) == key && meta[key.size()] == '=' )
         start = 0;
      else
      {
         start = meta.find( "\n" + key + "=" );
         FC_ASSERT( start != string::npos, "Key '${k}' not found!", ("k",key) );
         ++start;
      }
      start += key.size() + 1;
      size_t lf = meta.find( "\n", start );
      if( lf == string::npos ) lf = meta.size();
      return meta.substr( start, lf - start );
   }

   bool wallet_api_impl::verify_encapsulated_message( const string& message )
   {
      signed_message msg;
      size_t begin_p = message.find( ENC_HEADER );
      FC_ASSERT( begin_p != string::npos, "BEGIN MESSAGE line not found!" );
      size_t meta_p = message.find( ENC_META, begin_p );
      FC_ASSERT( meta_p != string::npos, "BEGIN META line not found!" );
      FC_ASSERT( meta_p >= begin_p + ENC_HEADER.size() + 1, "Missing message!?" );
      size_t sig_p = message.find( ENC_SIG, meta_p );
      FC_ASSERT( sig_p != string::npos, "BEGIN SIGNATURE line not found!" );
      FC_ASSERT( sig_p >= meta_p + ENC_META.size(), "Missing metadata?!" );
      size_t end_p = message.find( ENC_FOOTER, meta_p );
      FC_ASSERT( end_p != string::npos, "END MESSAGE line not found!" );
      FC_ASSERT( end_p >= sig_p + ENC_SIG.size() + 1, "Missing signature?!" );

      msg.message = message.substr( begin_p + ENC_HEADER.size(), meta_p - begin_p - ENC_HEADER.size() - 1 );
      const string meta = message.substr( meta_p + ENC_META.size(), sig_p - meta_p - ENC_META.size() );
      const string sig = message.substr( sig_p + ENC_SIG.size(), end_p - sig_p - ENC_SIG.size() - 1 );

      msg.meta.account = meta_extract( meta, "account" );
      msg.meta.memo_key = public_key_type( meta_extract( meta, "memokey" ) );
      msg.meta.block = boost::lexical_cast<uint32_t>( meta_extract( meta, "block" ) );
      msg.meta.time = meta_extract( meta, "timestamp" );
      msg.signature = variant(sig).as< fc::ecc::compact_signature >( 5 );

      return verify_signed_message( msg );
   }

   /** BSIP-149: Verify the ECDSA canary signature. */
   bool wallet_api_impl::verify_ecdsa_canary()
   {
      // Published canary data from BSIP-149
      static const string CANARY_SEED = "BTS-PQ-1 Canary Seed: 2026-12-08";
      static const string CANARY_MESSAGE = "BTS-PQ-1 ECDSA Canary: The classical curve is broken";
      static const string CANARY_PUBLIC_KEY_B58 = "BTS86ooEtMVyM2nnPKEgmHE66zoVjnkZUX4C9A3Nfx4mPHxFsahNT";
      static const string CANARY_SIGNATURE_HEX = "75dd91b7e86828f804519c8651fb2fe722c31ce961836a29e6593074c751e5de1728baa22881c8a822144d7bb0e56f904c24ec3f49d3de1a4a9a3b49829da14e";

      // 1. Derive seed hash from CANARY_SEED
      fc::sha256 seed_hash = fc::sha256::hash( CANARY_SEED.c_str(), CANARY_SEED.size() );

      // 2. Regenerate private key from seed hash (deterministic keygen)
      fc::ecc::private_key sk = fc::ecc::private_key::regenerate( seed_hash );

      // 3. Derive public key
      fc::ecc::public_key pk = sk.get_public_key();

      // 4. Verify against published base58 public key
      fc::optional<fc::ecc::public_key> expected_pk = fc::ecc::public_key::from_base58( CANARY_PUBLIC_KEY_B58 );
      if( !expected_pk || pk != *expected_pk )
         return false;

      // 5. Sign the message deterministically (RFC 6979)
      fc::ecc::compact_signature sig = sk.sign_compact( fc::sha256::hash( CANARY_MESSAGE.c_str(), CANARY_MESSAGE.size() ) );

      // 6. Compare with published signature.
      // compact_signature is 65 bytes: [1-byte header][32-byte r][32-byte s].
      // CANARY_SIGNATURE_HEX is 64-byte r||s (no header byte). Compare only
      // the first 64 bytes (r||s), skipping the header byte at offset 0.
      string computed_sig_hex = fc::to_hex( (const char*)sig.data() + 1, 64 );
      return computed_sig_hex == CANARY_SIGNATURE_HEX;
   }

   signed_transaction wallet_api_impl::add_transaction_signature( signed_transaction tx, 
          bool broadcast )
   {
      set<public_key_type> approving_key_set = get_owned_required_keys(tx, false);

      if ( ( ( tx.ref_block_num == 0 && tx.ref_block_prefix == 0 ) ||
             tx.expiration == fc::time_point_sec() ) &&
           tx.signatures.empty() )
      {
         auto dyn_props = get_dynamic_global_properties();
         auto parameters = get_global_properties().parameters;
         fc::time_point_sec now = dyn_props.time;
         tx.set_reference_block( dyn_props.head_block_id );
         tx.set_expiration( now + parameters.maximum_time_until_expiration );
      }
      for ( const public_key_type &key : approving_key_set )
         tx.sign( get_private_key( key ), _chain_id );

      if ( broadcast )
      {
         try
         {
            _remote_net_broadcast->broadcast_transaction( tx );
         }
         catch ( const fc::exception &e )
         {
            elog( "Caught exception while broadcasting tx ${id}:  ${e}",
                  ("id", tx.id().str())("e", e.to_detail_string()) );
            FC_THROW( "Caught exception while broadcasting tx" );
         }
      }

      return tx;
   }

   signed_transaction wallet_api_impl::sign_transaction( signed_transaction tx, bool broadcast )
   {
      return sign_transaction2(tx, {}, broadcast);
   }

   signed_transaction wallet_api_impl::sign_transaction2( signed_transaction tx,
                                                          const vector<public_key_type>& signing_keys, bool broadcast)
   {
      set<public_key_type> approving_key_set = get_owned_required_keys(tx);

      // Add any explicit keys to the approving_key_set
      for (const public_key_type& explicit_key : signing_keys) {
         approving_key_set.insert(explicit_key);
      }

      auto dyn_props = get_dynamic_global_properties();
      tx.set_reference_block( dyn_props.head_block_id );
      uint32_t expiration_time_offset = 0;

      // BTS-PQ-1 / upstream: duplicate-transaction avoidance. If we have recently
      // generated this exact transaction id, bump the expiration time by one second
      // and regenerate to avoid submitting a duplicate transaction id.
      auto tx_id = tx.id();
      auto itr = _recently_generated_transactions.find( tx_id );
      if ( itr != _recently_generated_transactions.end() )
      {
         expiration_time_offset = 1;
         tx.set_expiration( dyn_props.time + fc::seconds( 30 + expiration_time_offset ) );
         tx.set_reference_block( dyn_props.head_block_id );
         tx_id = tx.id();
      }

      for( const public_key_type& key : approving_key_set )
         tx.sign( get_private_key(key), _chain_id );

      // BTS-PQ-1: Sign with PQ keys for accounts that have PQ authorities.
      // A3 I1 / BSIP-147: each ML-DSA-87 signature covers the per-key message
      // SHA-256(pq_leg_digest || key_id), exactly what check_authority() verifies.
      // pq_leg_digest itself excludes all signatures (it packs the base
      // transaction under the legacy format), so signing order does not matter.
      set<chain::pq_public_key_type> required_pq_keys = get_owned_required_pq_keys( tx );
      if( !required_pq_keys.empty() )
      {
         fc::sha256 pq_leg_digest = tx.pq_leg_digest( _chain_id );
         for( const chain::pq_public_key_type& key : required_pq_keys )
         {
            fc::sha256 key_id = key.key_id();
            fc::sha256::encoder enc;
            fc::raw::pack( enc, pq_leg_digest );
            fc::raw::pack( enc, key_id );
            fc::sha256 per_key_message = enc.result();

            fc::mldsa87_private_key priv_key = get_pq_private_key( key );
            std::vector<char> sig = priv_key.sign( std::vector<char>(
               per_key_message.data(), per_key_message.data() + 32 ) );
            tx.pq_signatures.value.push_back(
               graphene::protocol::pq_signature_type( 0, key_id, sig ) );
         }
      }

      if ( broadcast )
      {
         try
         {
            _remote_net_broadcast->broadcast_transaction( tx );
         }
         catch ( const fc::exception &e )
         {
            elog( "Caught exception while broadcasting tx ${id}:  ${e}",
                  ("id", tx.id().str())("e", e.to_detail_string()) );
            throw;
         }
      }

      // Record the transaction id for duplicate-transaction avoidance
      _recently_generated_transactions.insert(
         recently_generated_transaction_record{
            dyn_props.time,
            tx_id
         }
      );

      // Prune old entries (older than 5 minutes)
      auto& time_index = _recently_generated_transactions.get<timestamp_index>();
      auto cutoff = dyn_props.time - fc::seconds( 300 );
      while ( !time_index.empty() && time_index.begin()->generation_time < cutoff )
         time_index.erase( time_index.begin() );

      return tx;
   }

   fc::ecc::private_key wallet_api_impl::get_private_key(const public_key_type& id)const
   {
      auto it = _keys.find(id);
      FC_ASSERT( it != _keys.end() );

      fc::optional< fc::ecc::private_key > privkey = wif_to_key( it->second );
      FC_ASSERT( privkey );
      return *privkey;
   }

   fc::ecc::private_key wallet_api_impl::get_private_key_for_account(const account_object& account)const
   {
      vector<public_key_type> active_keys = account.active.get_keys();
      if (active_keys.size() != 1)
         FC_THROW("Expecting a simple authority with one active key");
      return get_private_key(active_keys.front());
   }

   /**
    * Import the private key into the wallet, and associate it in some way (?) with the
    * given account name.
    *
    * @returns true if the key matches a current active/owner/memo key for the named
    *          account, false otherwise (but it is stored either way)
    */
   bool wallet_api_impl::import_key(string account_name_or_id, string wif_key)
   {
      fc::optional<fc::ecc::private_key> optional_private_key = wif_to_key(wif_key);
      if (!optional_private_key)
         FC_THROW("Invalid private key");
      graphene::chain::public_key_type wif_pub_key = optional_private_key->get_public_key();

      account_object account = get_account( account_name_or_id );

      // make a list of all current public keys for the named account
      flat_set<public_key_type> all_keys_for_account;
      std::vector<public_key_type> active_keys = account.active.get_keys();
      std::vector<public_key_type> owner_keys = account.owner.get_keys();
      std::copy(active_keys.begin(), active_keys.end(),
            std::inserter( all_keys_for_account, all_keys_for_account.end()));
      std::copy(owner_keys.begin(), owner_keys.end(),
            std::inserter( all_keys_for_account, all_keys_for_account.end()));
      all_keys_for_account.insert(account.options.memo_key);

      _keys[wif_pub_key] = wif_key;

      _wallet.update_account(account);
      _wallet.extra_keys[account.get_id()].insert(wif_pub_key);

      return all_keys_for_account.find(wif_pub_key) != all_keys_for_account.end();
   }

   /**
    * Get the required public keys to sign the transaction which had been
    * owned by us
    *
    * NOTE, if `erase_existing_sigs` set to true, the original trasaction's
    * signatures will be erased
    *
    * @param tx           The transaction to be signed
    * @param erase_existing_sigs
    *        The transaction could have been partially signed already,
    *        if set to false, the corresponding public key of existing
    *        signatures won't be returned.
    *        If set to true, the existing signatures will be erased and
    *        all required keys returned.
    */
   set<public_key_type> wallet_api_impl::get_owned_required_keys( signed_transaction &tx,
          bool erase_existing_sigs )
   {
      set<public_key_type> pks = _remote_db->get_potential_signatures( tx );
      flat_set<public_key_type> owned_keys;
      owned_keys.reserve( pks.size() );
      std::copy_if( pks.begin(), pks.end(),
                    std::inserter( owned_keys, owned_keys.end() ),
                    [this]( const public_key_type &pk ) {
                       return _keys.find( pk ) != _keys.end();
                     } );

      if ( erase_existing_sigs )
         tx.signatures.clear();

      return _remote_db->get_required_signatures( tx, owned_keys );
   }

   /**
    * Get the required PQ public keys to sign the transaction which had been
    * owned by us (BTS-PQ-1).
    *
    * @param tx           The transaction to be signed
    * @returns set of PQ public keys we own that are required to sign
    */
   set<chain::pq_public_key_type> wallet_api_impl::get_owned_required_pq_keys( signed_transaction &tx )
   {
      set<chain::pq_public_key_type> pqs = _remote_db->get_potential_signatures_pq( tx );
      flat_set<chain::pq_public_key_type> owned_pq_keys;
      owned_pq_keys.reserve( pqs.size() );
      std::copy_if( pqs.begin(), pqs.end(),
                    std::inserter( owned_pq_keys, owned_pq_keys.end() ),
                    [this]( const chain::pq_public_key_type &pk ) {
                       return _pq_keys.find( pk ) != _pq_keys.end();
                     } );

      return _remote_db->get_required_signatures_pq( tx, owned_pq_keys );
   }

   flat_set<public_key_type> wallet_api_impl::get_transaction_signers(const signed_transaction &tx) const
   {
      return tx.get_signature_keys(_chain_id);
   }

   signed_transaction wallet_api_impl::approve_proposal( const string& fee_paying_account, const string& proposal_id,
          const approval_delta& delta, bool broadcast )
   {
      proposal_update_operation update_op;

      update_op.fee_paying_account = get_account(fee_paying_account).id;
      update_op.proposal = fc::variant(proposal_id, 1).as<proposal_id_type>( 1 );
      // make sure the proposal exists
      get_object( update_op.proposal );

      for( const std::string& name : delta.active_approvals_to_add )
         update_op.active_approvals_to_add.insert( get_account( name ).get_id() );
      for( const std::string& name : delta.active_approvals_to_remove )
         update_op.active_approvals_to_remove.insert( get_account( name ).get_id() );
      for( const std::string& name : delta.owner_approvals_to_add )
         update_op.owner_approvals_to_add.insert( get_account( name ).get_id() );
      for( const std::string& name : delta.owner_approvals_to_remove )
         update_op.owner_approvals_to_remove.insert( get_account( name ).get_id() );
      for( const std::string& name : delta.key_approvals_to_add )
         update_op.key_approvals_to_add.insert( public_key_type( name ) );
      for( const std::string& name : delta.key_approvals_to_remove )
         update_op.key_approvals_to_remove.insert( public_key_type( name ) );

      signed_transaction tx;
      tx.operations.push_back(update_op);
      set_operation_fees(tx, get_global_properties().parameters.get_current_fees());
      tx.validate();
      return sign_transaction(tx, broadcast);
   }

// BTS-PQ-1: parse a stored PQ private key. Two encodings exist in the wallet:
//   "PQ-WIF:" + base58(32-byte ML-DSA-87 seed)   (import_pq_key / brainkey import)
//   fc::variant text of fc::mldsa87_private_key  (native format)
static fc::mldsa87_private_key parse_pq_private_key_string( const std::string& stored )
{
   if( stored.rfind( fc::PQ_WIF_PREFIX, 0 ) == 0 )
   {
      std::vector<char> seed_bytes = fc::from_base58( stored.substr( strlen( fc::PQ_WIF_PREFIX ) ) );
      FC_ASSERT( seed_bytes.size() == 32, "PQ-WIF seed must be 32 bytes, got ${n}",
                 ("n", seed_bytes.size()) );
      std::array<unsigned char, 32> seed_arr{};
      std::memcpy( seed_arr.data(), seed_bytes.data(), 32 );
      return fc::mldsa87_private_key::from_seed( seed_arr );
   }

   fc::variant v( stored );
   return v.as<fc::mldsa87_private_key>( 1 );
}

// BTS-PQ-1: Get PQ private key for decryption
fc::mldsa87_private_key wallet_api_impl::get_pq_private_key( const chain::pq_public_key_type& id )const
{
   auto it = _pq_keys.find(id);
   FC_ASSERT( it != _pq_keys.end(), "PQ private key not found in wallet for key_id: ${id}", ("id", id) );

   return parse_pq_private_key_string( it->second );
}

/**
 * Import a PQ private key into the wallet (BTS-PQ-1)
 *
 * @param account_name_or_id - account name or ID to associate with the key
 * @param pq_wif_key - PQ private key in WIF-like format (PQ-WIF:base58data)
 * @returns true if successful
 */
bool wallet_api_impl::import_pq_key( string account_name_or_id, string pq_wif_key )
{
   try
   {
      fc::mldsa87_private_key priv_key = parse_pq_private_key_string( pq_wif_key );
      chain::pq_public_key_type pq_pub_key( 0, priv_key.public_key().data() ); // tag 0 = ML-DSA-87
      _pq_keys[pq_pub_key] = pq_wif_key;
      return true;
   }
   catch (const fc::exception&)
   {
      return false;
   }
}

bool wallet_api_impl::import_pq_memo_key( string account_name_or_id, string dk_hex )
{
   std::vector<char> dk_data( dk_hex.size() / 2 );
   fc::from_hex( dk_hex, dk_data.data(), dk_data.size() );
   FC_ASSERT( dk_data.size() == fc::ML_KEM_1024_DECAP_KEY_SIZE,
              "PQ memo decapsulation key must be ${n} bytes, got ${a}",
              ("n", fc::ML_KEM_1024_DECAP_KEY_SIZE)("a", dk_data.size()) );

   fc::mlkem_decapsulation_key dk = fc::mlkem_decapsulation_key::from_data( dk_data );
   fc::mlkem_encapsulation_key ek = dk.public_key();
   chain::pq_kem_key_type pq_ek( ek.data() );
   _pq_memo_keys[pq_ek] = dk_hex;
   return true;
}

string wallet_api_impl::export_pq_memo_key( const string& account_name_or_id )const
{
   const account_object& account_data = get_account( account_name_or_id );
   FC_ASSERT( account_data.options.pq_memo_key.value.valid(),
              "Account ${a} has no PQ memo key", ("a", account_name_or_id) );
   const chain::pq_kem_key_type& ek = *account_data.options.pq_memo_key.value;
   auto it = _pq_memo_keys.find( ek );
   FC_ASSERT( it != _pq_memo_keys.end(),
              "Wallet does not hold the PQ memo key for ${a}", ("a", account_name_or_id) );
   return it->second;
}

vector<pq_brain_key_info> wallet_api_impl::derive_pq_keys_from_brain_key(
      const string& brain_key, uint32_t account_index,
      const std::vector<char>& extra_entropy )const
{
   return graphene::wallet::utility::derive_pq_keys_from_brain_key( brain_key, account_index, _chain_id, extra_entropy );
}

string wallet_api_impl::import_pq_key_from_brain_key( const string& brain_key, uint32_t account_index,
                                                      const string& role )
{
   vector<pq_brain_key_info> derived = derive_pq_keys_from_brain_key( brain_key, account_index, {} );
   for( const pq_brain_key_info& info : derived )
   {
      if( info.role != role )
         continue;

      if( role == "memo" )
      {
         FC_ASSERT( import_pq_memo_key( "", info.mlkem_decapsulation_key_hex ),
                    "failed to register derived PQ memo key" );
      }

      // Register the ML-DSA key for signing.
      fc::mldsa87_private_key priv_key = parse_pq_private_key_string( info.wif_priv_key );
      chain::pq_public_key_type pq_pub_key( 0, priv_key.public_key().data() );
      _pq_keys[pq_pub_key] = info.wif_priv_key;
      return info.mldsa_pub_key;
   }

   FC_ASSERT( false, "role must be owner, active or memo" );
}

} } } // namespace graphene::wallet::detail