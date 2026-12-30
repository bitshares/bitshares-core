/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Archive tier client implementation (Phase 3, §7).
 *
 * Provides an HTTP archive_tier_client that fetches pruned blocks,
 * transactions, and objects from a remote archive provider.
 */

#include <graphene/app/archive_tier.hpp>

#include <fc/io/json.hpp>
#include <fc/crypto/hex.hpp>
#include <fc/exception/exception.hpp>

#include <string>
#include <cstdint>

namespace graphene { namespace app {

namespace {

/// Parse an archive-tier URL of the form http://host:port/path_prefix
/// into host, port, and path prefix.
struct parsed_url {
   std::string host;
   uint16_t    port = 80;
   std::string path_prefix;
};

parsed_url parse_archive_url( const std::string& url )
{
   parsed_url result;
   std::string rest = url;

   if( rest.size() > 7 && rest.substr( 0, 7 ) == "http://" )
      rest = rest.substr( 7 );
   else if( rest.size() > 8 && rest.substr( 0, 8 ) == "https://" )
      rest = rest.substr( 8 ); // fc::http::connection is TCP only; no TLS

   auto path_pos = rest.find( '/' );
   if( path_pos == std::string::npos )
   {
      result.host = rest;
      result.path_prefix = "";
   }
   else
   {
      result.host = rest.substr( 0, path_pos );
      result.path_prefix = rest.substr( path_pos );
      if( !result.path_prefix.empty() && result.path_prefix.back() != '/' )
         result.path_prefix += '/';
   }

   auto port_pos = result.host.find( ':' );
   if( port_pos != std::string::npos )
   {
      result.port = static_cast<uint16_t>( std::stoul( result.host.substr( port_pos + 1 ) ) );
      result.host = result.host.substr( 0, port_pos );
   }

   return result;
}

} // anonymous namespace

http_archive_tier_client::http_archive_tier_client( std::string base_url )
   : archive_tier_client( std::move( base_url ) )
{
   auto parsed = parse_archive_url( _base_url );
   _host = std::move( parsed.host );
   _port = parsed.port;
   _path_prefix = std::move( parsed.path_prefix );
}

template<typename T>
archive_fetch_result<T> http_archive_tier_client::do_get( const std::string& path )
{
   try
   {
      auto endpoints = fc::resolve( _host, _port );
      if( endpoints.empty() )
         return { false, T(), "archive tier DNS resolution failed for " + _host };

      fc::http::connection conn;
      conn.connect_to( endpoints.front() );

      auto full_path = _path_prefix + path;
      auto reply = conn.request( "GET", full_path );

      if( reply.status == fc::http::reply::OK )
      {
         try
         {
            T value = fc::json::from_string( reply.body_as_string ).as<T>( 100 );
            return { true, value, "" };
         }
         catch( const fc::exception& )
         {
            return { false, T(), "failed to parse archive tier response for " + full_path };
         }
         catch( ... )
         {
            return { false, T(), "failed to parse archive tier response for " + full_path };
         }
      }
      else if( reply.status == fc::http::reply::NotFound )
      {
         return { false, T(), "not found on archive tier: " + full_path };
      }
      else
      {
         return { false, T(),
                  "archive tier returned HTTP " + std::to_string( reply.status ) + " for " + full_path };
      }
   }
   catch( const fc::exception& e )
   {
      return { false, T(), "archive tier connection error: " + std::string( e.what() ) };
   }
   catch( ... )
   {
      return { false, T(), "archive tier connection error" };
   }
}

archive_fetch_result<std::string> http_archive_tier_client::do_raw_get( const std::string& path )
{
   try
   {
      auto endpoints = fc::resolve( _host, _port );
      if( endpoints.empty() )
         return { false, std::string(), "archive tier DNS resolution failed for " + _host };

      fc::http::connection conn;
      conn.connect_to( endpoints.front() );

      auto full_path = _path_prefix + path;
      auto reply = conn.request( "GET", full_path );

      if( reply.status == fc::http::reply::OK )
         return { true, reply.body_as_string, "" };
      else if( reply.status == fc::http::reply::NotFound )
         return { false, std::string(), "not found on archive tier: " + full_path };
      else
         return { false, std::string(),
                  "archive tier returned HTTP " + std::to_string( reply.status ) + " for " + full_path };
   }
   catch( const fc::exception& e )
   {
      return { false, std::string(), "archive tier connection error: " + std::string( e.what() ) };
   }
   catch( ... )
   {
      return { false, std::string(), "archive tier connection error" };
   }
}

archive_fetch_result< graphene::protocol::signed_block >
http_archive_tier_client::fetch_block( const graphene::protocol::block_id_type& id )
{
   std::string id_str = fc::to_hex( (const char*)&id, sizeof( id ) );
   auto path = "blocks/" + id_str;
   return do_get< graphene::protocol::signed_block >( path );
}

archive_fetch_result< graphene::protocol::signed_block >
http_archive_tier_client::fetch_block_by_number( uint32_t block_num )
{
   auto path = "blocks/by_number/" + std::to_string( block_num );
   return do_get< graphene::protocol::signed_block >( path );
}

archive_fetch_result< graphene::protocol::signed_transaction >
http_archive_tier_client::fetch_transaction( const graphene::protocol::transaction_id_type& id )
{
   std::string id_str = fc::to_hex( (const char*)&id, sizeof( id ) );
   auto path = "transactions/" + id_str;
   return do_get< graphene::protocol::signed_transaction >( path );
}

archive_fetch_result< fc::variant >
http_archive_tier_client::fetch_object( const graphene::db::object_id_type& id )
{
   auto path = "objects/" + std::to_string( id.space() ) + "." + std::to_string( id.type() ) + "." + std::to_string( id.instance() );
   auto raw = do_raw_get( path );
   if( !raw.found )
      return { false, fc::variant(), raw.error };

   try
   {
      fc::variant v = fc::json::from_string( raw.value );
      return { true, v, "" };
   }
   catch( ... )
   {
      return { false, fc::variant(), "failed to parse object JSON from archive tier: " + path };
   }
}

} } // namespace graphene::app
