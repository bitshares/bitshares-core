/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Archive tier client interface for serving pruned history (Phase 3, §7).
 *
 * The archive tier is an optional external provider of historical blocks,
 * transactions, and object states below the pruning horizon. A public API
 * node with pruning enabled can redirect clients to the archive tier via
 * --archive-tier-url. This interface is a stub: no HTTP/P2P transport is
 * implemented yet. Operators must arrange their own archive source.
 */

#pragma once

#include <graphene/protocol/block.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/chain/database.hpp>

#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>
#include <fc/variant.hpp>
#include <fc/network/http/connection.hpp>
#include <fc/network/resolve.hpp>

#include <string>
#include <cstdint>
#include <memory>

namespace graphene { namespace app {

/// Result of an archive tier fetch. Either holds the requested data or
/// an error message.
template<typename T>
struct archive_fetch_result {
   bool found = false;
   T value;
   std::string error;
};

/// Client interface for an archive tier serving pruned history.
/// No transport is implemented in this stub; derived classes must provide
/// the actual fetch logic (HTTP, P2P, etc.).
class archive_tier_client {
public:
   explicit archive_tier_client( std::string base_url )
      : _base_url( std::move( base_url ) ) {}
   virtual ~archive_tier_client() = default;

   /// Fetch a block from the archive tier by block ID.
   virtual archive_fetch_result< graphene::protocol::signed_block > fetch_block( const graphene::protocol::block_id_type& id ) = 0;

   /// Fetch a block from the archive tier by block number.
   virtual archive_fetch_result< graphene::protocol::signed_block > fetch_block_by_number( uint32_t block_num )
   {
      (void)block_num;
      return { false, graphene::protocol::signed_block(), "archive tier fetch_block_by_number not implemented" };
   }

   /// Fetch a transaction from the archive tier.
   virtual archive_fetch_result< graphene::protocol::signed_transaction > fetch_transaction( const graphene::protocol::transaction_id_type& id ) = 0;

   /// Fetch an object's variant from the archive tier.
   virtual archive_fetch_result< fc::variant > fetch_object( const graphene::db::object_id_type& id ) = 0;

   const std::string& base_url() const { return _base_url; }

protected:
   std::string _base_url;
};

/// HTTP implementation of the archive tier client.
/// Makes GET requests to --archive-tier-url for blocks, transactions,
/// and objects below the pruning horizon.
class http_archive_tier_client : public archive_tier_client {
public:
   explicit http_archive_tier_client( std::string base_url );

   archive_fetch_result< graphene::protocol::signed_block > fetch_block( const graphene::protocol::block_id_type& id ) override;
   archive_fetch_result< graphene::protocol::signed_block > fetch_block_by_number( uint32_t block_num ) override;
   archive_fetch_result< graphene::protocol::signed_transaction > fetch_transaction( const graphene::protocol::transaction_id_type& id ) override;
   archive_fetch_result< fc::variant > fetch_object( const graphene::db::object_id_type& id ) override;

private:
   std::string _host;
   uint16_t _port = 80;
   std::string _path_prefix;

   template<typename T>
   archive_fetch_result<T> do_get( const std::string& path );
   archive_fetch_result<std::string> do_raw_get( const std::string& path );
};

/// Default client that reports "not implemented" for every fetch.
/// Useful as a placeholder until a real archive tier transport exists.
class stub_archive_tier_client : public archive_tier_client {
public:
   using archive_tier_client::archive_tier_client;

   archive_fetch_result< graphene::protocol::signed_block > fetch_block( const graphene::protocol::block_id_type& id ) override {
      (void)id;
      return { false, graphene::protocol::signed_block(), "archive tier fetch not implemented" };
   }

   archive_fetch_result< graphene::protocol::signed_transaction > fetch_transaction( const graphene::protocol::transaction_id_type& id ) override {
      (void)id;
      return { false, graphene::protocol::signed_transaction(), "archive tier fetch not implemented" };
   }

   archive_fetch_result< fc::variant > fetch_object( const graphene::db::object_id_type& id ) override {
      (void)id;
      return { false, fc::variant(), "archive tier fetch not implemented" };
   }
};

} } // namespace graphene::app
