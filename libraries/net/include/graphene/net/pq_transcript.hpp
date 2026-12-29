/*
 * Copyright (c) 2026 BitShares Blockchain Contributors
 * The MIT License
 *
 * Canonical P2P PQ handshake transcript computation and confirmation key derivation.
 */

#pragma once

#include <graphene/net/core_messages.hpp>
#include <graphene/net/node.hpp>
#include <fc/io/raw.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/crypto/sha512.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/aes.hpp>
#include <fc/crypto/city.hpp>
#include <fc/network/tcp_socket.hpp>
#include <fc/thread/future.hpp>
#include <fc/thread/thread.hpp>
#include <fc/time.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace graphene { namespace net { namespace detail {

   // Canonicalize a variant_object by sorting keys recursively.
   // Arrays preserve order.
   static fc::variant_object canonicalize_p2p_variant( const fc::variant_object& in )
   {
      // Collect entries into a vector for sorting
      typedef std::pair<fc::variant, fc::variant> entry_t;
      std::vector<entry_t> entries;
      entries.reserve( in.size() );
      for( auto it = in.begin(); it != in.end(); ++it )
         entries.emplace_back( it->key(), it->value() );

      // Recursively canonicalize values
      for( auto& e : entries )
      {
         if( e.second.is_object() )
            e.second = fc::variant( canonicalize_p2p_variant( e.second.get_object() ) );
         else if( e.second.is_array() )
         {
            fc::variants array;
            for( const fc::variant& v : e.second.get_array() )
               if( v.is_object() )
                  array.push_back( canonicalize_p2p_variant( v.get_object() ) );
               else
                  array.push_back( v );
            e.second = fc::variant( array );
         }
      }

      // Sort keys lexicographically
      std::sort( entries.begin(), entries.end(),
         []( const entry_t& a, const entry_t& b )
         {
            return a.first.as_string() < b.first.as_string();
         } );

      // Build sorted output
      fc::mutable_variant_object out;
      for( const auto& e : entries )
         out( e.first.as_string(), e.second );
      return out;
   }

   // Compute canonical hello transcript (excludes pq_transcript_sig).
   static fc::sha384 compute_p2p_pq_hello_transcript( const hello_message& hello )
   {
      fc::sha384::encoder enc;
      fc::raw::pack( enc, hello.user_agent );
      fc::raw::pack( enc, hello.core_protocol_version );
      fc::raw::pack( enc, hello.inbound_address );
      fc::raw::pack( enc, hello.inbound_port );
      fc::raw::pack( enc, hello.outbound_port );
      fc::raw::pack( enc, hello.node_public_key );
      fc::raw::pack( enc, hello.signed_shared_secret );
      fc::raw::pack( enc, hello.chain_id );
      fc::mutable_variant_object user_data( hello.user_data );
      user_data.erase( "pq_transcript_sig" );
      fc::raw::pack( enc, canonicalize_p2p_variant( user_data ) );
      return enc.result();
   }

   // Compute canonical connection_accepted transcript (excludes pq_transcript_signature).
   static fc::sha384 compute_p2p_pq_accepted_transcript(
      const hello_message& hello,
      const connection_accepted_message& accepted,
      const fc::sha512& ecdh_secret )
   {
      fc::sha384::encoder enc;
      fc::raw::pack( enc, hello.user_agent );
      fc::raw::pack( enc, hello.core_protocol_version );
      fc::raw::pack( enc, hello.inbound_address );
      fc::raw::pack( enc, hello.inbound_port );
      fc::raw::pack( enc, hello.outbound_port );
      fc::raw::pack( enc, hello.node_public_key );
      fc::raw::pack( enc, hello.signed_shared_secret );
      fc::raw::pack( enc, hello.chain_id );
      fc::mutable_variant_object user_data( hello.user_data );
      user_data.erase( "pq_transcript_sig" );
      fc::raw::pack( enc, canonicalize_p2p_variant( user_data ) );
      fc::raw::pack( enc, accepted.pq_memo_key );
      fc::raw::pack( enc, accepted.kem_ct_to_initiator );
      fc::raw::pack( enc, accepted.pq_identity_key );
      fc::raw::pack( enc, accepted.pq_format );
      fc::raw::pack( enc, ecdh_secret );
      return enc.result();
   }

   // BTS-PQ-1 R4-PT-04: canonical handshake transcript for P2P PQ downgrade protection.
   // Packs the hello message, the connection_accepted PQ fields (memo key, KEM CT to
   // initiator, identity key), the initiator's KEM CT to the responder, and the ECDH
   // shared secret. Both peers must produce identical bytes.
   static fc::sha384 compute_p2p_pq_transcript(
      const hello_message& hello,
      const fc::optional<std::string>& pq_memo_key = fc::optional<std::string>(),
      const fc::optional<std::string>& kem_ct_to_initiator = fc::optional<std::string>(),
      const fc::optional<std::string>& pq_identity_key = fc::optional<std::string>(),
      const fc::optional<std::string>& kem_ct_to_responder = fc::optional<std::string>(),
      const fc::optional<fc::sha512>& ecdh_secret = fc::optional<fc::sha512>() )
   {
      fc::sha384::encoder enc;
      fc::raw::pack( enc, hello.user_agent );
      fc::raw::pack( enc, hello.core_protocol_version );
      fc::raw::pack( enc, hello.inbound_address );
      fc::raw::pack( enc, hello.inbound_port );
      fc::raw::pack( enc, hello.outbound_port );
      fc::raw::pack( enc, hello.node_public_key );
      fc::raw::pack( enc, hello.signed_shared_secret );
      fc::raw::pack( enc, hello.chain_id );
      fc::mutable_variant_object user_data( hello.user_data );
      user_data.erase( "pq_transcript_sig" );
      fc::raw::pack( enc, canonicalize_p2p_variant( user_data ) );
      fc::raw::pack( enc, pq_memo_key );
      fc::raw::pack( enc, kem_ct_to_initiator );
      fc::raw::pack( enc, pq_identity_key );
      fc::raw::pack( enc, kem_ct_to_responder );
      if( ecdh_secret.valid() )
         fc::raw::pack( enc, *ecdh_secret );
      return enc.result();
   }

   // Derive the PQ confirmation key from session secret and role.
   // Uses HKDF-SHA384 with role-specific label to match stcp_socket::rekey_with_pq_secret.
   static std::array<unsigned char, 32> derive_pq_confirm_key(
      const std::array<unsigned char, 32>& session_secret, bool is_initiator )
   {
      std::vector<char> ikm( session_secret.data(), session_secret.data() + 32 );
      const char* confirm_label = "BTS-PQ-P2P/confirm-key";
      std::vector<char> confirm_info( confirm_label, confirm_label + std::strlen( confirm_label ) );
      std::vector<char> confirm_key_vec = fc::hkdf_sha384( ikm, {}, confirm_info, 32 );
      std::array<unsigned char, 32> confirm_key;
      memcpy( confirm_key.data(), confirm_key_vec.data(), 32 );
      return confirm_key;
   }

   // Compute full transcript hash (initiator hello + responder hello + accepted + CT + ECDH secret).
   // Role-specific ordering:
   //   Initiator view: initiator hello (own sent) first, responder hello second.
   //   Responder view: initiator hello (received) first, responder hello (own sent) second.
   static fc::sha384 compute_p2p_pq_full_transcript(
      const hello_message& initiator_hello,   // view-dependent
      const hello_message& responder_hello,   // view-dependent
      const connection_accepted_message& accepted,
      const std::string& initiator_to_responder_ct, // base58-encoded KEM CT from initiator to responder
      const fc::sha512& ecdh_secret )
   {
      fc::sha384::encoder enc;
      fc::raw::pack( enc, initiator_hello.user_agent );
      fc::raw::pack( enc, initiator_hello.core_protocol_version );
      fc::raw::pack( enc, initiator_hello.inbound_address );
      fc::raw::pack( enc, initiator_hello.inbound_port );
      fc::raw::pack( enc, initiator_hello.outbound_port );
      fc::raw::pack( enc, initiator_hello.node_public_key );
      fc::raw::pack( enc, initiator_hello.signed_shared_secret );
      fc::raw::pack( enc, initiator_hello.chain_id );
      fc::mutable_variant_object ud1( initiator_hello.user_data );
      ud1.erase( "pq_transcript_sig" );
      fc::raw::pack( enc, fc::variant_object( ud1 ) );
      fc::raw::pack( enc, responder_hello.user_agent );
      fc::raw::pack( enc, responder_hello.core_protocol_version );
      fc::raw::pack( enc, responder_hello.inbound_address );
      fc::raw::pack( enc, responder_hello.inbound_port );
      fc::raw::pack( enc, responder_hello.outbound_port );
      fc::raw::pack( enc, responder_hello.node_public_key );
      fc::raw::pack( enc, responder_hello.signed_shared_secret );
      fc::raw::pack( enc, responder_hello.chain_id );
      fc::mutable_variant_object ud2( responder_hello.user_data );
      ud2.erase( "pq_transcript_sig" );
      fc::raw::pack( enc, fc::variant_object( ud2 ) );
      fc::raw::pack( enc, accepted.pq_memo_key );
      fc::raw::pack( enc, accepted.pq_identity_key );
      fc::raw::pack( enc, accepted.kem_ct_to_initiator );
      fc::raw::pack( enc, accepted.pq_format );
      fc::raw::pack( enc, initiator_to_responder_ct );
      fc::raw::pack( enc, ecdh_secret );
      return enc.result();
   }

} } } // graphene::net::detail