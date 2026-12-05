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

#include <graphene/protocol/transaction_v2.hpp>
#include <graphene/net/config.hpp>

#include <fc/crypto/ripemd160.hpp>
#include <fc/crypto/elliptic.hpp>
#include <fc/crypto/pq.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/network/ip.hpp>
#include <fc/time.hpp>
#include <fc/variant_object.hpp>
#include <fc/exception/exception.hpp>
#include <fc/io/enum_type.hpp>

#include <graphene/protocol/block.hpp>

#include <vector>

namespace graphene { namespace net {
  using graphene::protocol::signed_transaction;
  using graphene::protocol::block_id_type;
  using graphene::protocol::transaction_id_type;
  using graphene::protocol::signed_block;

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
    trx_message_v2_type                          = 1002,  ///< v2 transaction (BSIP PQ-A), from HF-PQ1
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
    pq_handshake_message_type                    = 5018,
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

   /// v2 transaction with segregated signatures (BSIP PQ-A section 4)
   struct trx_message_v2
   {
      static const core_message_type_enum type;

      graphene::protocol::signed_transaction_v2 trx;
      trx_message_v2() = default;
      explicit trx_message_v2(const graphene::protocol::signed_transaction_v2& signed_trx) :
        trx(signed_trx)
      {}
   };

   /// true for the item types that carry a transaction
   inline bool is_transaction_item_type( uint32_t item_type )
   {
      return item_type == trx_message_type || item_type == trx_message_v2_type;
   }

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

  struct hello_message
  {
    static const core_message_type_enum type;

    std::string                user_agent;
    uint32_t                   core_protocol_version;
    fc::ip::address            inbound_address;
    uint16_t                   inbound_port;
    uint16_t                   outbound_port;
    node_id_t                  node_public_key;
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

  /**
   * Optional post-quantum hybrid handshake (plan section 4.2, Phase 2). Sent only to a peer
   * whose hello offered an ephemeral ML-KEM-1024 key ("pq_kem_ek" in user_data), so nodes
   * without this feature never receive it. The sender encapsulates to that key and, right after
   * this message, encrypts everything it sends with
   *   HKDF-SHA-512( ss_ecdh || ss_mlkem, "BTS-P2P-PQ/v1/session" || transcript )
   * The receiver switches to the same key for everything it reads after this message. The
   * sender's post-quantum node identity (ML-DSA-65 and SLH-DSA-SHA2-128f, both required)
   * signs the transcript, which binds the stcp ECDH secret, both hello KEM keys and the
   * ciphertext.
   */
  struct pq_handshake_message
  {
    static const core_message_type_enum type;

    std::vector<char>     kem_ciphertext;       ///< ML-KEM-1024 ciphertext to the peer's hello key
    fc::pq::public_key    identity_lattice;     ///< ML-DSA-65
    fc::pq::public_key    identity_hash;        ///< SLH-DSA-SHA2-128f
    fc::pq::signature     signature_lattice;
    fc::pq::signature     signature_hash;
  };

  struct connection_accepted_message
  {
    static const core_message_type_enum type;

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

    address_request_message() {}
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
                 (trx_message_v2_type)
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
                 (pq_handshake_message_type)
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
FC_REFLECT_TYPENAME( graphene::net::trx_message_v2 )
FC_REFLECT_TYPENAME( graphene::net::item_id )
FC_REFLECT_TYPENAME( graphene::net::item_ids_inventory_message )
FC_REFLECT_TYPENAME( graphene::net::blockchain_item_ids_inventory_message )
FC_REFLECT_TYPENAME( graphene::net::fetch_blockchain_item_ids_message )
FC_REFLECT_TYPENAME( graphene::net::fetch_items_message )
FC_REFLECT_TYPENAME( graphene::net::item_not_available_message )
FC_REFLECT_TYPENAME( graphene::net::hello_message )
FC_REFLECT_TYPENAME( graphene::net::pq_handshake_message )
FC_REFLECT_TYPENAME( graphene::net::connection_accepted_message )
FC_REFLECT_TYPENAME( graphene::net::connection_rejected_message )
FC_REFLECT_TYPENAME( graphene::net::address_request_message )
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

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::trx_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::block_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::trx_message_v2 )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::item_id )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::item_ids_inventory_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::blockchain_item_ids_inventory_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::fetch_blockchain_item_ids_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::fetch_items_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::item_not_available_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::hello_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::pq_handshake_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::connection_accepted_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::connection_rejected_message )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::address_request_message )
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

#include <unordered_map>
#include <fc/crypto/city.hpp>
#include <fc/crypto/sha224.hpp>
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
