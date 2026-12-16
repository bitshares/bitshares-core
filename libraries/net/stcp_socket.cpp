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
#include <assert.h>

#include <algorithm>
#include <cstring>

#include <fc/crypto/hex.hpp>
#include <fc/crypto/aes.hpp>
#include <fc/crypto/aes_gcm.hpp>
#include <fc/crypto/city.hpp>
#include <fc/crypto/hmac.hpp>
#include <fc/crypto/hybrid.hpp>
#include <fc/log/logger.hpp>
#include <fc/network/ip.hpp>
#include <fc/exception/exception.hpp>

#include <graphene/net/stcp_socket.hpp>

namespace graphene { namespace net {

stcp_socket::stcp_socket()
#ifndef NDEBUG
   : _read_buffer_in_use(false),
     _write_buffer_in_use(false)
#endif
{
}
stcp_socket::~stcp_socket()
{
}

void stcp_socket::do_key_exchange()
{
  _priv_key = fc::ecc::private_key::generate();
  fc::ecc::public_key pub = _priv_key.get_public_key();
  fc::ecc::public_key_data s = pub.serialize();
  std::shared_ptr<char> serialized_key_buffer(new char[sizeof(fc::ecc::public_key_data)], [](char* p){ delete[] p; });
  memcpy(serialized_key_buffer.get(), (char*)&s, sizeof(fc::ecc::public_key_data));
  _sock.write( serialized_key_buffer, sizeof(fc::ecc::public_key_data) );
  _sock.read( serialized_key_buffer, sizeof(fc::ecc::public_key_data) );
  fc::ecc::public_key_data rpub;
  memcpy((char*)&rpub, serialized_key_buffer.get(), sizeof(fc::ecc::public_key_data));

  _shared_secret = _priv_key.get_shared_secret( rpub );
//    ilog("shared secret ${s}", ("s", shared_secret) );
  _send_aes.init( fc::sha256::hash( (char*)&_shared_secret, sizeof(_shared_secret) ),
                  fc::city_hash_crc_128((char*)&_shared_secret,sizeof(_shared_secret) ) );
  _recv_aes.init( fc::sha256::hash( (char*)&_shared_secret, sizeof(_shared_secret) ),
                  fc::city_hash_crc_128((char*)&_shared_secret,sizeof(_shared_secret) ) );
}


void stcp_socket::connect_to( const fc::ip::endpoint& remote_endpoint )
{
  _sock.connect_to( remote_endpoint );
  do_key_exchange();
}

void stcp_socket::bind( const fc::ip::endpoint& local_endpoint )
{
  _sock.bind(local_endpoint);
}

/**
 *   This method must read at least 16 bytes at a time from
 *   the underlying TCP socket so that it can decrypt them. It
 *   will buffer any left-over.
 */
size_t stcp_socket::readsome( char* buffer, size_t len )
{ try {
    if( _using_pq_gcm )
    {
      // AES-256-GCM: read nonce (12 bytes) || ciphertext || tag (16 bytes)
      // We know the plaintext length (len), so wire bytes = len + 12 + 16
      const std::size_t wire_bytes = len + 12 + 16;
      if (!_read_buffer)
        _read_buffer.reset(new char[wire_bytes], [](char* p){ delete[] p; });

      // Read nonce (12 bytes) - blocks until all 12 bytes received
      char nonce_buf[12];
      _sock.read( nonce_buf, 12 );

      // Read ciphertext + tag (len + 16 bytes) - blocks until all received
      _sock.read( _read_buffer.get(), wire_bytes - 12 );

      fc::aes_gcm_sealed_box box;
      box.nonce.assign( nonce_buf, nonce_buf + 12 );
      box.ciphertext.assign( _read_buffer.get(), _read_buffer.get() + len );
      box.tag.assign( _read_buffer.get() + len, _read_buffer.get() + len + 16 );

      std::vector<char> plaintext = fc::aes_256_gcm_open(
         *reinterpret_cast<const std::array<unsigned char, 32>*>(_pq_gcm_key.data()),
         box );

      size_t plaintext_len = std::min<size_t>(plaintext.size(), len);
      memcpy( buffer, plaintext.data(), plaintext_len );
      _recv_nonce_counter++;
      return plaintext_len;
    }

    assert( len > 0 && (len % 16) == 0 );

#ifndef NDEBUG
    // This code was written with the assumption that you'd only be making one call to readsome
    // at a time so it reuses _read_buffer.  If you really need to make concurrent calls to
    // readsome(), you'll need to prevent reusing _read_buffer here
    struct check_buffer_in_use {
      bool& _buffer_in_use;
      check_buffer_in_use(bool& buffer_in_use) : _buffer_in_use(buffer_in_use) { assert(!_buffer_in_use); _buffer_in_use = true; }
      ~check_buffer_in_use() { assert(_buffer_in_use); _buffer_in_use = false; }
    } buffer_in_use_checker(_read_buffer_in_use);
#endif

    const size_t read_buffer_length = 4096;
    if (!_read_buffer)
      _read_buffer.reset(new char[read_buffer_length], [](char* p){ delete[] p; });

    len = std::min<size_t>(read_buffer_length, len);

    size_t s = _sock.readsome( _read_buffer, len, 0 );
    if( s % 16 )
    {
      _sock.read(_read_buffer, 16 - (s%16), s);
      s += 16-(s%16);
    }
    _recv_aes.decode( _read_buffer.get(), s, buffer );
    return s;
} FC_RETHROW_EXCEPTIONS( warn, "", ("len",len) ) }


size_t stcp_socket::readsome( const std::shared_ptr<char>& buf, size_t len, size_t offset )
{
  return readsome(buf.get() + offset, len);
}

bool stcp_socket::eof()const
{
  return _sock.eof();
}

size_t stcp_socket::writesome( const char* buffer, size_t len )
{ try {
    if( _using_pq_gcm )
    {
      // AES-256-GCM: nonce (12 bytes) || ciphertext || tag (16 bytes)
      // Use incrementing counter as nonce for uniqueness.
      std::array<unsigned char, 12> nonce;
      memcpy( nonce.data(), &_send_nonce_counter, 8 );
      // Fill remaining 4 bytes with zeros (counter is 8 bytes, nonce is 12)
      memset( nonce.data() + 8, 0, 4 );

      fc::aes_gcm_sealed_box box = fc::aes_256_gcm_seal(
         *reinterpret_cast<const std::array<unsigned char, 32>*>(_pq_gcm_key.data()),
         std::vector<char>( buffer, buffer + len ) );

      // Override nonce with our counter-based nonce
      box.nonce.assign( nonce.begin(), nonce.end() );

      size_t total_len = 12 + box.ciphertext.size() + 16;
      const std::size_t write_buffer_length = 4096 + 12 + 16;
      if (!_write_buffer)
        _write_buffer.reset(new char[write_buffer_length], [](char* p){ delete[] p; });

      // Write nonce || ciphertext || tag
      char* ptr = _write_buffer.get();
      memcpy( ptr, box.nonce.data(), 12 );
      ptr += 12;
      memcpy( ptr, box.ciphertext.data(), box.ciphertext.size() );
      ptr += box.ciphertext.size();
      memcpy( ptr, box.tag.data(), 16 );

      _sock.write( _write_buffer, total_len );
      _send_nonce_counter++;
      return total_len;
    }

    assert( len > 0 && (len % 16) == 0 );

#ifndef NDEBUG
    // This code was written with the assumption that you'd only be making one call to writesome
    // at a time so it reuses _write_buffer.  If you really need to make concurrent calls to
    // writesome(), you'll need to prevent reusing _write_buffer here
    struct check_buffer_in_use {
      bool& _buffer_in_use;
      check_buffer_in_use(bool& buffer_in_use) : _buffer_in_use(buffer_in_use) { assert(!_buffer_in_use); _buffer_in_use = true; }
      ~check_buffer_in_use() { assert(_buffer_in_use); _buffer_in_use = false; }
    } buffer_in_use_checker(_write_buffer_in_use);
#endif

    const std::size_t write_buffer_length = 4096;
    if (!_write_buffer)
      _write_buffer.reset(new char[write_buffer_length], [](char* p){ delete[] p; });
    len = std::min<size_t>(write_buffer_length, len);
    memset(_write_buffer.get(), 0, len); // just in case aes.encode screws up
    /**
     * every sizeof(crypt_buf) bytes the aes channel
     * has an error and doesn't decrypt properly...  disable
     * for now because we are going to upgrade to something
     * better.
     */
    uint32_t ciphertext_len = _send_aes.encode( buffer, len, _write_buffer.get() );
    assert(ciphertext_len == len);
    _sock.write( _write_buffer, ciphertext_len );
    return ciphertext_len;
} FC_RETHROW_EXCEPTIONS( warn, "", ("len",len) ) }

size_t stcp_socket::writesome( const std::shared_ptr<const char>& buf, size_t len, size_t offset )
{
  return writesome(buf.get() + offset, len);
}

void stcp_socket::flush()
{
  _sock.flush();
}


void stcp_socket::close()
{
  try
  {
    _sock.close();
  }FC_RETHROW_EXCEPTIONS( warn, "error closing stcp socket" );
}

void stcp_socket::accept()
{
  do_key_exchange();
}

void stcp_socket::rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret )
{
  // Derive separate keys via HKDF-SHA-384 with distinct info labels
  // (Arena R4-PT-07: key separation between record encryption and confirmation).
  std::vector<char> ikm( pq_secret.data(), pq_secret.data() + 32 );
  const char* record_label = "BTS-PQ-P2P/record-key";
  const char* confirm_label = "BTS-PQ-P2P/confirm-key";
  std::vector<char> record_info( record_label, record_label + std::strlen( record_label ) );
  std::vector<char> confirm_info( confirm_label, confirm_label + std::strlen( confirm_label ) );
  std::vector<char> record_key_vec = fc::hkdf_sha384( ikm, {}, record_info, 32 );
  std::vector<char> confirm_key_vec = fc::hkdf_sha384( ikm, {}, confirm_info, 32 );

  memcpy( _pq_gcm_key.data(), record_key_vec.data(), 32 );
  memcpy( _pq_confirm_key.data(), confirm_key_vec.data(), 32 );

  // Reset nonce counters for the new session.
  _send_nonce_counter = 0;
  _recv_nonce_counter = 0;

  // Switch to PQ AES-256-GCM record layer.
  _using_pq_gcm = true;

  ilog( "PQ session key rekey completed: separate record and confirmation keys derived via HKDF-SHA-384" );
}


}} // namespace graphene::net