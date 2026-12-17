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
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/custom.hpp>
#include <graphene/chain/evaluator.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/registry_object.hpp>
#include <graphene/chain/account_object.hpp>

#include <fc/io/json.hpp>

namespace graphene { namespace chain {

   class custom_evaluator : public evaluator<custom_evaluator>
   {
      public:
         typedef custom_operation operation_type;

         void_result do_evaluate( const custom_operation& o )
   {
      // R2-CB-02: Gate registry custom operations behind PQ serialization
      // activation. Pre-fork nodes must not accept registry_object entries
      // they cannot parse.
      if( o.id == graphene::protocol::CUSTOM_OP_TYPE_REGISTRY )
         FC_ASSERT( db().is_pq_serialization_active(),
                    "Registry custom operations require PQ serialization to be active" );
      return void_result();
   }

         void_result do_apply( const custom_operation& o )
         { try {
            // BTS-PQ-1 / WP-C8: If this custom_operation carries a PQ key registry
            // entry (id == CUSTOM_OP_TYPE_REGISTRY), parse the JSON payload and
            // upsert a registry_object for the account.
            if( o.id == graphene::protocol::CUSTOM_OP_TYPE_REGISTRY )
            {
               try
               {
                  fc::variant v = fc::json::from_string( std::string( o.data.begin(), o.data.end() ) );
                  const auto& obj = v.get_object();

                  std::string account_str;
                  std::vector<char> pq_memo_key;
                  std::string fingerprint;
                  std::vector<char> witness_quorum;

                  if( obj.contains( "account" ) )
                     account_str = obj["account"].as_string();
                  if( obj.contains( "pq_memo_key" ) )
                  {
                     const auto& key_v = obj["pq_memo_key"];
                     if( key_v.is_string() )
                     {
                        // Base58-encoded BTSKEM key → decode to raw ML-KEM-1024 bytes.
                        // R4-PM-06: use ML-KEM codec (BTSKEM prefix), not ML-DSA codec.
                        auto ek = fc::mlkem_encapsulation_key::from_base58( key_v.as_string() );
                        pq_memo_key = ek.data();
                     }
                     else if( key_v.is_array() )
                     {
                        // Raw byte array
                        for( const auto& b : key_v.get_array() )
                           pq_memo_key.push_back( static_cast<char>( b.as_int64() & 0xff ) );
                     }
                  }
                  if( obj.contains( "fingerprint" ) )
                     fingerprint = obj["fingerprint"].as_string();
                  if( obj.contains( "witness_quorum" ) )
                  {
                     const auto& wq = obj["witness_quorum"];
                     if( wq.is_array() )
                     {
                        for( const auto& sig : wq.get_array() )
                        {
                           std::string sig_str = sig.as_string();
                           witness_quorum.insert( witness_quorum.end(), sig_str.begin(), sig_str.end() );
                        }
                     }
                  }

                  if( account_str.empty() )
                     FC_THROW( "Registry entry missing account field" );

                  database& d = db();
                  account_id_type account_id;

                  // Resolve account: try object_id string first (e.g. "1.2.5"),
                  // then fall back to by_name lookup in the account index.
                  try
                  {
                     fc::variant oid_var( account_str );
                     object_id_type oid;
                     fc::from_variant( oid_var, oid );
                     account_id = account_id_type( oid );
                  }
                  catch( const fc::exception& )
                  {
                     const auto& aidx = d.get_index_type< account_index >().indices().get< by_name >();
                     auto itr = aidx.find( account_str );
                     if( itr == aidx.end() )
                        FC_THROW( "Account '${a}' not found", ("a", account_str) );
                     account_id = itr->id;
                  }

                  // R4-PM-06: bind registry entry to signing account. The payload
                  // account must be the custom_operation payer or be listed in
                  // required_auths; otherwise any account could claim any registry entry.
                  FC_ASSERT( account_id == o.payer || o.required_auths.count( account_id ) > 0,
                             "Registry payload account ${a} is not the payer or a required auth",
                             ("a", account_str) );

                  const auto& ridx = d.get_index_type< registry_index >().indices().get< by_account >();
                  auto ritr = ridx.find( account_id );
                  if( ritr != ridx.end() )
                  {
                     d.modify( *ritr, [&]( registry_object& r ) {
                        if( !pq_memo_key.empty() ) r.pq_memo_key = pq_memo_key;
                        if( !fingerprint.empty() ) r.fingerprint = fingerprint;
                        if( !witness_quorum.empty() ) r.witness_quorum = witness_quorum;
                     });
                  }
                  else
                  {
                     d.create< registry_object >( [&]( registry_object& r ) {
                        r.account = account_id;
                        r.pq_memo_key = pq_memo_key;
                        r.fingerprint = fingerprint;
                        r.witness_quorum = witness_quorum;
                     });
                  }
               }
               catch( const fc::exception& e )
               {
                  // Invalid registry payload — silently ignore (custom operations
                  // are application-layer data; malformed entries don't block consensus)
                  wlog( "Ignoring malformed registry custom_operation: ${e}", ("e", e.to_detail_string()) );
               }
            }
            return void_result();
         } FC_CAPTURE_AND_RETHROW( (o) ) }
   };
} }