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
#include <graphene/app/pq_release.hpp>
#include <graphene/app/pq_release_data.hpp>

#include <fc/io/json.hpp>
#include <fc/variant_object.hpp>

namespace graphene { namespace app {

void parse_pq_release_keys( const std::string& json, pq_release_config& cfg )
{
   const fc::variant v = fc::json::from_string( json );
   const fc::variant_object& o = v.get_object();
   if( o.contains( "threshold" ) )
      cfg.threshold = static_cast<uint32_t>( o["threshold"].as_uint64() );
   if( o.contains( "keys" ) )
      for( const auto& k : o["keys"].get_array() )
      {
         const protocol::public_key_type key( k.as_string() );
         FC_ASSERT( protocol::is_pq_commitment( key ), "Release key ${k} is not a post-quantum key", ("k", k) );
         cfg.keys.insert( key );
      }
}

std::vector<protocol::pq_release_checkpoints> parse_pq_release_checkpoints( const std::string& json )
{
   const fc::variant v = fc::json::from_string( json );
   if( v.is_array() )
      return v.as<std::vector<protocol::pq_release_checkpoints>>( 10 );
   return { v.as<protocol::pq_release_checkpoints>( 10 ) };
}

pq_release_config embedded_pq_release_config()
{
   pq_release_config cfg;
   parse_pq_release_keys( pq_release::embedded_release_keys_json, cfg );
   cfg.sets = parse_pq_release_checkpoints( pq_release::embedded_checkpoints_json );
   return cfg;
}

} } // graphene::app
