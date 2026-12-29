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
#include <algorithm>
#include <boost/endian/buffers.hpp>

#include <graphene/protocol/types.hpp>

#include <fc/io/varint.hpp>
#include <fc/network/ip.hpp>
#include <fc/crypto/ripemd160.hpp>

namespace graphene { namespace net {

  /**
   *  Defines an 8 byte header that is always present because the minimum encrypted packet
   *  size is 8 bytes (blowfish).  The maximum message size is defined in config.hpp. The channel,
   *  and message type is also included because almost every channel will have a message type
   *  field and we might as well include it in the 8 byte header to save space.
   */
  // P2P protocol version for the message frame. Version 1 is the legacy
// secp256k1-only format; version 2 is the BTS-PQ-1 format with PQ fields
// in user_data. Protocol version is negotiated via hello user_data
// (pq_version field), not a byte in the message header. All peers use the
// same 8-byte legacy header (size + msg_type) for framing compatibility.
constexpr uint8_t P2P_PROTOCOL_VERSION_LEGACY = 1;
constexpr uint8_t P2P_PROTOCOL_VERSION_PQ = 2;

struct message_header
  {
     boost::endian::little_uint32_buf_t size;   // number of bytes in message, capped at MAX_MESSAGE_SIZE
     boost::endian::little_uint32_buf_t msg_type;  // every channel gets a 16 bit message type specifier
     message_header()
     {
        size = 0;
        msg_type = 0;
     }
  };

  using message_hash_type = fc::ripemd160;

  /**
   *  Abstracts the process of packing/unpacking a message for a
   *  particular channel.
   */
  struct message : public message_header
  {
     std::vector<char> data;

     message(){}

     message( message&& m )
     :message_header(m),data( std::move(m.data) ){}

     message( const message& m )
     :message_header(m),data( m.data ){}

     /**
      *  Assumes that T::type specifies the message type
      */
     template<typename T>
     message( const T& m )
     {
        msg_type = T::type;
        data     = fc::raw::pack(m);
        size     = (uint32_t)data.size();

        // BTS-PQ-1 F1: legacy-compatible framing. When a PQ handshake message
        // (connection_accepted_message=5007 or address_request_message=5009) packs
        // to all zero bytes (every optional field absent), strip the payload so a
        // legacy peer receives the exact upstream bytes (empty payload).
        uint32_t mt = msg_type.value();
        if( mt == 5007u || mt == 5009u )
        {
           if( !data.empty() && std::all_of( data.begin(), data.end(), []( char c ){ return c == 0; } ) )
           {
              data.clear();
              size = 0;
           }
        }
     }

     message_hash_type id()const
     {
        return fc::ripemd160::hash( data.data(), (uint32_t)data.size() );
     }

     /**
      *  Automatically checks the type and deserializes T in the
      *  opposite process from the constructor.
      */
     template<typename T>
     T as()const
     {
         try {
          FC_ASSERT( msg_type.value() == T::type );
          T tmp;
          if( data.size() )
          {
             fc::datastream<const char*> ds( data.data(), data.size() );
             fc::raw::unpack( ds, tmp );
          }
          // When data is empty (legacy payload), tmp is already default-constructed
          // with all optional fields absent.
          return tmp;
         } FC_RETHROW_EXCEPTIONS( warn,
              "error unpacking network message as a '${type}'  ${x} !=? ${msg_type}",
              ("type", fc::get_typename<T>::name() )
              ("x", T::type)
              ("msg_type", msg_type.value())
              );
     }
  };

} } // graphene::net

FC_REFLECT_TYPENAME( graphene::net::message_header )
FC_REFLECT_TYPENAME( graphene::net::message )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::message_header)
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::net::message)
