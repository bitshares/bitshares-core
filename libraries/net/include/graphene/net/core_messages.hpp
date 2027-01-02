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

#include <graphene/net/config.hpp>

#include <fc/crypto/ripemd160.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/crypto/sha224.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/network/ip.hpp>
#include <fc/time.hpp>
#include <fc/variant_object.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/enum_type.hpp>
#include <fc/static_variant.hpp>

#include <graphene/protocol/block.hpp>

#include <vector>

namespace graphene { namespace net {
  using graphene::protocol::signed_transaction;
  using graphene::protocol::block_id_type;
  using graphene::protocol::transaction_id_type;
  using graphene::protocol::signed_block;

  // BTS-PQ-1 R4-PT-02: node_id_t restored to public_key_data (33 bytes) so
  // hello node_public_key serialises as exactly 33 bytes for legacy framing
  // compatibility. ML-DSA-87 identity travels in hello user_data (pq_identity_key)
  // rather than in node_id_t.
  typedef fc::ecc::public_key_data node_id_t;
  typedef fc::ripemd160 item_hash_t;
  struct item_id
  {
      uint32_t      item_type;
      item_hash_t   item_hash;

      item_id() {}
      item_id(uint32_t type, const item_hash_t& hash) :
        item_type(type),
        item_hash(hash)
      {}
      bool operator==(const item_id& other) const
      {
        return item_type == other.item_type &&
               item_hash == other.item_hash;
      }
  };

  enum core_message_type_enum
  {
    trx_message_type                             = 1000,
    block_message_type                           = 1001,
    core_message_type_first                      = 5000,
    item_ids_inventory_message_type              = 5001,
    blockchain_item_ids_inventory_message_type   = 5002,
    fetch_blockchain_item_ids_message_type       = 5003,
    fetch_items_message_type                     = 5004,
    item_not_available_message_type              = 5005,
    hello_message_type                           = 5006,
    connection_accepted_message_type             = 5007,
    connection_rejected_message_type             = 5008,
    address_request_message_type                 = 5009,
    address_message_type                         = 5010,
    closing_connection_message_type              = 5011,
    current_time_request_message_type            = 5012,
    current_time_reply_message_type              = 5013,
    check_firewall_message_type                  = 5014,
    check_firewall_reply_message_type            = 5015,
    get_current_connections_request_message_type = 5016,
    get_current_connections_reply_message_type   = 5017,
    pq_key_confirmation_message_type             = 5098,
    chunk_manifest_request_message_type          = 5050,
    chunk_manifest_response_message_type         = 5051,
    segment_request_message_type                 = 5052,
    segment_response_message_type                = 5053,
    core_message_type_last                       = 5099
  };

  const uint32_t core_protocol_version = GRAPHENE_NET_PROTOCOL_VERSION;

   struct trx_message
   {
      static const core_message_type_enum type;

      graphene::protocol::precomputable_transaction trx;
      trx_message() = default;
      explicit trx_message(const graphene::protocol::signed_transaction& signed_trx) :
        trx(signed_trx)
      {}
   };

   struct block_message
   {
      static const core_message_type_enum type;

      block_message(){}
      block_message(const signed_block& blk )
      :block(blk),block_id(blk.id()){}

      signed_block    block;
      block_id_type   block_id;

   };

  struct item_ids_inventory_message
  {
    static const core_message_type_enum type;

    uint32_t item_type;
    std::vector<item_hash_t> item_hashes_available;

    item_ids_inventory_message() {}
    item_ids_inventory_message(uint32_t item_type, const std::vector<item_hash_t>& item_hashes_available) :
      item_type(item_type),
      item_hashes_available(item_hashes_available)
    {}
  };

  struct blockchain_item_ids_inventory_message
  {
    static const core_message_type_enum type;

    uint32_t total_remaining_item_count;
    uint32_t item_type;
    std::vector<item_hash_t> item_hashes_available;

    blockchain_item_ids_inventory_message() {}
    blockchain_item_ids_inventory_message(uint32_t total_remaining_item_count,
                                          uint32_t item_type,
                                          const std::vector<item_hash_t>& item_hashes_available) :
      total_remaining_item_count(total_remaining_item_count),
      item_type(item_type),
      item_hashes_available(item_hashes_available)
    {}
  };

  struct fetch_blockchain_item_ids_message
  {
    static const core_message_type_enum type;

    uint32_t item_type;
    std::vector<item_hash_t> blockchain_synopsis;

    fetch_blockchain_item_ids_message() {}
    fetch_blockchain_item_ids_message(uint32_t item_type, const std::vector<item_hash_t>& blockchain_synopsis) :
      item_type(item_type),
      blockchain_synopsis(blockchain_synopsis)
    {}
  };

  struct fetch_items_message
  {
    static const core_message_type_enum type;

    uint32_t item_type;
    std::vector<item_hash_t> items_to_fetch;

    fetch_items_message() {}
    fetch_items_message(uint32_t item_type, const std::vector<item_hash_t>& items_to_fetch) :
      item_type(item_type),
      items_to_fetch(items_to_fetch)
    {}
  };

  struct item_not_available_message
  {
    static const core_message_type_enum type;

    item_id requested_item;

    item_not_available_message() {}
    item_not_available_message(const item_id& requested_item) :
      requested_item(requested_item)
    {}
  };

  // Summary of one segment within a chunk, carried in chunk manifest responses.
  struct segment_summary
  {
    static const core_message_type_enum type;

    uint32_t      segment_index = 0;
    uint32_t      start_height = 0;
    uint32_t      end_height = 0;
    uint32_t      block_count = 0;
    uint64_t      stored_size = 0;       // byte length of stored (codec) bytes on wire
    uint64_t      uncompressed_size = 0; // byte length of canonical uncompressed bytes
    uint8_t       codec = 0;             // segment_codec: 0=raw, 1=zlib, 2=zstd
    fc::sha256    segment_hash;          // SHA256 over stored bytes

    segment_summary() {}
  };

  struct chunk_manifest_request
  {
    static const core_message_type_enum type;

    uint32_t start_height = 0; // anchor height at chunk start (exclusive)
    uint32_t end_height = 0;   // anchor height at chunk end (inclusive)

    chunk_manifest_request() {}
    chunk_manifest_request( uint32_t s, uint32_t e ) : start_height( s ), end_height( e ) {}
  };

  struct chunk_manifest_response
  {
    static const core_message_type_enum type;

    uint32_t        start_height = 0;
    uint32_t        end_height = 0;
    block_id_type   start_block_id;
    block_id_type   end_block_id;
    uint32_t        block_count = 0;
    fc::sha256      chunk_hash; // SHA256 over canonical uncompressed bytes
    std::vector<segment_summary> segments;

    chunk_manifest_response() {}
  };

  struct segment_request
  {
    static const core_message_type_enum type;

    uint32_t start_height = 0;
    uint32_t end_height = 0;
    uint32_t segment_index = 0;

    segment_request() {}
    segment_request( uint32_t s, uint32_t e, uint32_t i )
      : start_height( s ), end_height( e ), segment_index( i ) {}
  };

  struct segment_response
  {
    static const core_message_type_enum type;

    uint32_t       start_height = 0;
    uint32_t       end_height = 0;
    uint32_t       segment_index = 0;
    std::vector<char> data; // stored (codec) segment bytes

    segment_response() {}
  };

  struct hello_message
  {
    static const core_message_type_enum type;

    std::string                user_agent;
    uint32_t                   core_protocol_version;
    fc::ip::address            inbound_address;
    uint16_t                   inbound_port;
    uint16_t                   outbound_port;
    node_id_t                  node_public_key;
    // BTS-PQ-1 Task 3.2: signed_shared_secret is a plain compact_signature (65 bytes)
    // for legacy compatibility. PQ transcript signature is in user_data only.
    fc::ecc::compact_signature signed_shared_secret;
    fc::sha256                 chain_id;
    fc::variant_object         user_data;

    hello_message() {}
    hello_message(const std::string& user_agent,
                  uint32_t core_protocol_version,
                  const fc::ip::address& inbound_address,
                  uint16_t inbound_port,
                  uint16_t outbound_port,
                  const node_id_t& node_public_key,
                  const fc::ecc::compact_signature& signed_shared_secret,
                  const fc::sha256& chain_id_arg,
                  const fc::variant_object& user_data ) :
      user_agent(user_agent),
      core_protocol_version(core_protocol_version),
      inbound_address(inbound_address),
      inbound_port(inbound_port),
      outbound_port(outbound_port),
      node_public_key(node_public_key),
      signed_shared_secret(signed_shared_secret),
      chain_id(chain_id_arg),
      user_data(user_data)
    {}
  };

  struct connection_accepted_message
  {
    static const core_message_type_enum type;

    // BTS-PQ-1 Task 3.2: P2P bidirectional KEM handshake
    // Responder's PQ memo key (ML-KEM-1024 encapsulation key, base58)
    fc::optional< std::string > pq_memo_key;
    // Responder's ML-DSA-87 identity key (base58), used to verify the transcript signature
    fc::optional< std::string > pq_identity_key;
    // Responder's KEM encapsulation to the initiator's key (base58)
    fc::optional< std::string > kem_ct_to_initiator;
    // BTS-PQ-1 Task 3.2: P2P transcript-signed downgrade protection
    // ML-DSA-87 signature over connection_accepted transcript
    fc::optional< std::string > pq_transcript_signature;
    // BTS-PQ-1 Arena R4-PT-08: responder's PQ format fingerprint
    fc::optional< std::string > pq_format;

    connection_accepted_message() {}
  };

  enum class rejection_reason_code { unspecified,
                                     different_chain,
                                     already_connected,
                                     connected_to_self,
                                     not_accepting_connections,
                                     blocked,
                                     invalid_hello_message,
                                     client_too_old };

  struct connection_rejected_message
  {
    static const core_message_type_enum type;

    std::string                                   user_agent;
    uint32_t                                      core_protocol_version;
    fc::ip::endpoint                              remote_endpoint;
    fc::enum_type<uint8_t, rejection_reason_code> reason_code;
    std::string                                   reason_string;

    connection_rejected_message() {}
    connection_rejected_message(const std::string& user_agent, uint32_t core_protocol_version,
                                const fc::ip::endpoint& remote_endpoint, rejection_reason_code reason_code,
                                const std::string& reason_string) :
      user_agent(user_agent),
      core_protocol_version(core_protocol_version),
      remote_endpoint(remote_endpoint),
      reason_code(reason_code),
      reason_string(reason_string)
    {}
  };

  struct address_request_message
  {
    static const core_message_type_enum type;

    // BTS-PQ-1 Task 3.2: initiator-to-responder ML-KEM-1024 ciphertext (base58).
    // Sent after connection_accepted so the responder can complete the
    // bidirectional KEM handshake.
    fc::optional< std::string > pq_kem_ct_to_responder;

    address_request_message() {}
  };

  struct pq_key_confirmation_message
  {
    static const core_message_type_enum type;

    // BTS-PQ-1 Task 3.2 / P2P-01: key confirmation after bidirectional KEM handshake.
    // Payload = HMAC-SHA-256(confirm_key, role || transcript_hash), where:
    //   - confirm_key = HKDF-SHA384(pq_session_secret, "BTS-PQ-P2P/confirm-key")
    //   - role = "initiator" (sent by initiator) or "responder" (sent by responder)
    //   - transcript_hash = SHA-384 of full handshake transcript (hello, both KEM CTs, ECDH secret)
    // This binds confirmation to role and full transcript to prevent reflection attacks.
    std::vector<char> confirmation;

    pq_key_confirmation_message() {}
  };

  enum class peer_connection_direction { unknown, inbound, outbound };
  enum class firewalled_state { unknown, firewalled, not_firewalled };

  struct address_info
  {
    fc::ip::endpoint          remote_endpoint;
    fc::time_point_sec        last_seen_time;
    fc::microseconds          latency;
    node_id_t                 node_id;
    fc::enum_type<uint8_t, peer_connection_direction> direction;
    fc::enum_type<uint8_t, firewalled_state> firewalled;

    address_info() {}
    address_info(const fc::ip::endpoint& remote_endpoint,
                 const fc::time_point_sec last_seen_time,
                 const fc::microseconds latency,
                 const node_id_t& node_id,
                 peer_connection_direction direction,
                 firewalled_state firewalled) :
      remote_endpoint(remote_endpoint),
      last_seen_time(last_seen_time),
      latency(latency),
      node_id(node_id),
      direction(direction),
      firewalled(firewalled)
    {}
  };

  struct address_message
  {
    static const core_message_type_enum type;

    std::vector<address_info> addresses;
  };

  struct closing_connection_message
  {
    static const core_message_type_enum type;

    std::string        reason_for_closing;
    bool               closing_due_to_error;
    fc::oexception     error;

    closing_connection_message() : closing_due_to_error(false) {}
    closing_connection_message(const std::string& reason_for_closing,
                               bool closing_due_to_error = false,
                               const fc::oexception& error = fc::oexception()) :
      reason_for_closing(reason_for_closing),
      closing_due_to_error(closing_due_to_error),
      error(error)
    {}
  };

  struct current_time_request_message
  {
    static const core_message_type_enum type;
    fc::time_point request_sent_time;

    current_time_request_message(){}
    current_time_request_message(const fc::time_point request_sent_time) :
      request_sent_time(request_sent_time)
    {}
  };

  struct current_time_reply_message
  {
    static const core_message_type_enum type;
    fc::time_point request_sent_time;
    fc::time_point request_received_time;
    fc::time_point reply_transmitted_time;

    current_time_reply_message(){}
    current_time_reply_message(const fc::time_point request_sent_time,
                               const fc::time_point request_received_time,
                               const fc::time_point reply_transmitted_time = fc::time_point()) :
      request_sent_time(request_sent_time),
      request_received_time(request_received_time),
      reply_transmitted_time(reply_transmitted_time)
    {}
  };

  struct check_firewall_message
  {
    static const core_message_type_enum type;
    node_id_t node_id;
    fc::ip::endpoint endpoint_to_check;
  };

  enum class firewall_check_result
  {
    unable_to_check,
    unable_to_connect,
    connection_successful
  };

  struct check_firewall_reply_message
  {
    static const core_message_type_enum type;
    node_id_t node_id;
    fc::ip::endpoint endpoint_checked;
    fc::enum_type<uint8_t, firewall_check_result> result;
  };

  struct get_current_connections_request_message
  {
    static const core_message_type_enum type;
  };

  struct current_connection_data
  {
    uint32_t           connection_duration; // in seconds
    fc::ip::endpoint   remote_endpoint;
    node_id_t          node_id;
    fc::microseconds   clock_offset;
    fc::microseconds   round_trip_delay;
    fc::enum_type<uint8_t, peer_connection_direction> connection_direction;
    fc::enum_type<uint8_t, firewalled_state> firewalled;
    fc::variant_object user_data;
  };

  struct get_current_connections_reply_message
  {
    static const core_message_type_enum type;
    uint32_t upload_rate_one_minute;
    uint32_t download_rate_one_minute;
    uint32_t upload_rate_fifteen_minutes;
    uint32_t download_rate_fifteen_minutes;
    uint32_t upload_rate_one_hour;
    uint32_t download_rate_one_hour;
    std::vector<current_connection_data> current_connections;
  };

} } // graphene::net

FC_REFLECT_ENUM( graphene::net::core_message_type_enum,
                 (trx_message_type)
                 (block_message_type)
                 (core_message_type_first)
                 (item_ids_inventory_message_type)
                 (blockchain_item_ids_inventory_message_type)
                 (fetch_blockchain_item_ids_message_type)
                 (fetch_items_message_type)
                 (item_not_available_message_type)
                 (hello_message_type)
                 (connection_accepted_message_type)
                 (connection_rejected_message_type)
                 (address_request_message_type)
                 (address_message_type)
                 (closing_connection_message_type)
                 (current_time_request_message_type)
                 (current_time_reply_message_type)
                 (check_firewall_message_type)
                 (check_firewall_reply_message_type)
                 (get_current_connections_request_message_type)
                 (get_current_connections_reply_message_type)
                 (pq_key_confirmation_message_type)
                 (chunk_manifest_request_message_type)
                 (chunk_manifest_response_message_type)
                 (segment_request_message_type)
                 (segment_response_message_type)
                 (core_message_type_last) )
FC_REFLECT_ENUM(graphene::net::rejection_reason_code, (unspecified)
                                                 (different_chain)
                                                 (already_connected)
                                                 (connected_to_self)
                                                 (not_accepting_connections)
                                                 (blocked)
                                                 (invalid_hello_message)
                                                 (client_too_old))
FC_REFLECT_ENUM(graphene::net::peer_connection_direction, (unknown)
                                                     (inbound)
                                                     (outbound))
FC_REFLECT_ENUM(graphene::net::firewalled_state, (unknown)
                                            (firewalled)
                                            (not_firewalled))
FC_REFLECT_ENUM(graphene::net::firewall_check_result, (unable_to_check)
                                                 (unable_to_connect)
                                                 (connection_successful))

FC_REFLECT_TYPENAME( graphene::net::trx_message )
FC_REFLECT_TYPENAME( graphene::net::block_message )
FC_REFLECT_TYPENAME( graphene::net::item_id )
FC_REFLECT_TYPENAME( graphene::net::item_ids_inventory_message )
FC_REFLECT_TYPENAME( graphene::net::blockchain_item_ids_inventory_message )
FC_REFLECT_TYPENAME( graphene::net::fetch_blockchain_item_ids_message )
FC_REFLECT_TYPENAME( graphene::net::fetch_items_message )
FC_REFLECT_TYPENAME( graphene::net::item_not_available_message )
FC_REFLECT_TYPENAME( graphene::net::hello_message )
FC_REFLECT_TYPENAME( graphene::net::connection_accepted_message )
FC_REFLECT_TYPENAME( graphene::net::connection_rejected_message )
FC_REFLECT_TYPENAME( graphene::net::address_request_message )
FC_REFLECT_TYPENAME( graphene::net::pq_key_confirmation_message )
FC_REFLECT_TYPENAME( graphene::net::address_info )
FC_REFLECT_TYPENAME( graphene::net::address_message )
FC_REFLECT_TYPENAME( graphene::net::closing_connection_message )
FC_REFLECT_TYPENAME( graphene::net::current_time_request_message )
FC_REFLECT_TYPENAME( graphene::net::current_time_reply_message )
FC_REFLECT_TYPENAME( graphene::net::check_firewall_message )
FC_REFLECT_TYPENAME( graphene::net::check_firewall_reply_message )
FC_REFLECT_TYPENAME( graphene::net::get_current_connections_request_message )
FC_REFLECT_TYPENAME( graphene::net::current_connection_data )
FC_REFLECT_TYPENAME( graphene::net::get_current_connections_reply_message )
FC_REFLECT_TYPENAME( graphene::net::segment_summary )
FC_REFLECT_TYPENAME( graphene::net::chunk_manifest_request )
FC_REFLECT_TYPENAME( graphene::net::chunk_manifest_response )
FC_REFLECT_TYPENAME( graphene::net::segment_request )
FC_REFLECT_TYPENAME( graphene::net::segment_response )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::trx_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::block_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::item_id )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::item_ids_inventory_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::blockchain_item_ids_inventory_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::fetch_blockchain_item_ids_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::fetch_items_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::item_not_available_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::hello_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::connection_accepted_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::connection_rejected_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::address_request_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::pq_key_confirmation_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::address_info )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::address_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::closing_connection_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::current_time_request_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::current_time_reply_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::check_firewall_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::check_firewall_reply_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::get_current_connections_request_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::current_connection_data )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::get_current_connections_reply_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::segment_summary )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::chunk_manifest_request )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::chunk_manifest_response )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::segment_request )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::segment_response )

//------------------------------------------------------------------------------
// BTS-PQ-1 F1: legacy-compatible optional-field codecs for handshake messages.
// Upstream (pre-PQ) connection_accepted_message and address_request_message had
// empty payloads. Emit zero bytes when every PQ optional is absent so a legacy
// peer receives the exact upstream bytes; otherwise emit the full optional
// sequence. Unpack treats an empty payload as legacy with all fields absent.
//------------------------------------------------------------------------------
namespace fc { namespace raw {

   inline bool has_pq_optional( const graphene::net::connection_accepted_message& v )
   {
      return v.pq_memo_key.valid() || v.pq_identity_key.valid() ||
             v.kem_ct_to_initiator.valid() || v.pq_transcript_signature.valid() ||
             v.pq_format.valid();
   }

   template<typename Stream>
   inline void pack( Stream& s, const graphene::net::connection_accepted_message& v,
                     uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      if( !has_pq_optional( v ) )
         return;
      fc::raw::pack( s, v.pq_memo_key, _max_depth );
      fc::raw::pack( s, v.pq_identity_key, _max_depth );
      fc::raw::pack( s, v.kem_ct_to_initiator, _max_depth );
      fc::raw::pack( s, v.pq_transcript_signature, _max_depth );
      fc::raw::pack( s, v.pq_format, _max_depth );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::net::connection_accepted_message& v,
                       uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      if( s.remaining() == 0 )
      {
         // Legacy empty payload: all PQ optionals absent.
         v = graphene::net::connection_accepted_message();
         return;
      }
      fc::raw::unpack( s, v.pq_memo_key, _max_depth );
      fc::raw::unpack( s, v.pq_identity_key, _max_depth );
      fc::raw::unpack( s, v.kem_ct_to_initiator, _max_depth );
      fc::raw::unpack( s, v.pq_transcript_signature, _max_depth );
      fc::raw::unpack( s, v.pq_format, _max_depth );
   }

   inline size_t pack_size( const graphene::net::connection_accepted_message& v )
   {
      if( !has_pq_optional( v ) )
         return 0;
      return fc::raw::pack_size( v.pq_memo_key ) +
             fc::raw::pack_size( v.pq_identity_key ) +
             fc::raw::pack_size( v.kem_ct_to_initiator ) +
             fc::raw::pack_size( v.pq_transcript_signature ) +
             fc::raw::pack_size( v.pq_format );
   }

   template<typename Stream>
   inline void pack( Stream& s, const graphene::net::address_request_message& v,
                     uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      if( !v.pq_kem_ct_to_responder.valid() )
         return;
      fc::raw::pack( s, v.pq_kem_ct_to_responder, _max_depth );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::net::address_request_message& v,
                       uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      if( s.remaining() == 0 )
      {
         // Legacy empty payload: PQ optional absent.
         v = graphene::net::address_request_message();
         return;
      }
      fc::raw::unpack( s, v.pq_kem_ct_to_responder, _max_depth );
   }

   inline size_t pack_size( const graphene::net::address_request_message& v )
   {
      if( !v.pq_kem_ct_to_responder.valid() )
         return 0;
      return fc::raw::pack_size( v.pq_kem_ct_to_responder );
   }

} } // fc::raw

#include <unordered_map>
#include <fc/crypto/city.hpp>
namespace std
{
    template<>
    struct hash<graphene::net::item_id>
    {
       size_t operator()(const graphene::net::item_id& item_to_hash) const
       {
          return fc::city_hash_size_t((char*)&item_to_hash, sizeof(item_to_hash));
       }
    };
}
