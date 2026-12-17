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

#include <openssl/evp.h>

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
      // AES-256-GCM length-prefixed record (R4-PT-03 / GLM F17):
      //   uint32_t plaintext_length (4 bytes, little-endian)
      //   nonce (12 bytes, counter-based)
      //   ciphertext (plaintext_length bytes)
      //   tag (16 bytes)
      // Directional recv key; receiver compares nonce to expected counter.

      // Read the 4-byte length prefix.
      char len_prefix[4];
      _sock.read( len_prefix, 4 );
      uint32_t plaintext_len = (uint8_t)len_prefix[0]
                             | ((uint8_t)len_prefix[1] << 8)
                             | ((uint8_t)len_prefix[2] << 16)
                             | ((uint8_t)len_prefix[3] << 24);
      if( plaintext_len > len )
      {
         wlog( "PQ GCM record length ${l} exceeds requested ${n}", ("l", plaintext_len)("n", len) );
         _sock.close();
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_record_overflow" );
      }

      // Read nonce (12 bytes).
      char nonce_buf[12];
      _sock.read( nonce_buf, 12 );

      // Verify nonce matches expected receive counter (replay / reorder protection).
      uint8_t expected_nonce[12];
      memcpy( expected_nonce, &_recv_nonce_counter, 8 );
      memset( expected_nonce + 8, 0, 4 );
      if( memcmp( nonce_buf, expected_nonce, 12 ) != 0 )
      {
         wlog( "PQ GCM nonce mismatch: expected counter ${c}, closing connection",
               ("c", _recv_nonce_counter) );
         _sock.close();
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_nonce_mismatch" );
      }

      // Read ciphertext + tag.
      if (!_read_buffer)
         _read_buffer.reset(new char[plaintext_len + 16], [](char* p){ delete[] p; });
      _sock.read( _read_buffer.get(), plaintext_len + 16 );

      fc::aes_gcm_sealed_box box;
      box.nonce.assign( nonce_buf, nonce_buf + 12 );
      box.ciphertext.assign( _read_buffer.get(), _read_buffer.get() + plaintext_len );
      box.tag.assign( _read_buffer.get() + plaintext_len, _read_buffer.get() + plaintext_len + 16 );

      std::vector<char> plaintext = fc::aes_256_gcm_open(
         *reinterpret_cast<const std::array<unsigned char, 32>*>(_pq_recv_key.data()),
         box );

      memcpy( buffer, plaintext.data(), plaintext.size() );
      _recv_nonce_counter++;
      return plaintext.size();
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
      // AES-256-GCM length-prefixed record (R4-PT-03 / GLM F17):
      //   uint32_t plaintext_length (4 bytes, little-endian)
      //   nonce (12 bytes, counter-based)
      //   ciphertext (plaintext_length bytes)
      //   tag (16 bytes)
      // Directional send key; counter nonce never repeats with the same key.

      std::vector<char> plaintext( buffer, buffer + len );

      // Counter-based nonce: 8-byte send counter + 4 zero bytes.
      std::array<unsigned char, 12> nonce;
      memcpy( nonce.data(), &_send_nonce_counter, 8 );
      memset( nonce.data() + 8, 0, 4 );

      // Seal with the counter nonce (aes_256_gcm_seal uses a random nonce,
      // so we perform the EVP operations directly to bind the counter nonce).
      EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
      if ( !ctx )
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_seal: EVP_CIPHER_CTX_new failed" );
      if ( EVP_EncryptInit_ex( ctx, EVP_aes_256_gcm(), nullptr,
                               _pq_send_key.data(),
                               nonce.data() ) != 1 )
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_seal: EVP_EncryptInit_ex failed" );

      int out_len = 0;
      std::vector<char> ciphertext( plaintext.size() + EVP_MAX_BLOCK_LENGTH );
      if ( EVP_EncryptUpdate( ctx,
                              reinterpret_cast<unsigned char*>( ciphertext.data() ),
                              &out_len,
                              reinterpret_cast<const unsigned char*>( plaintext.data() ),
                              static_cast<int>( plaintext.size() ) ) != 1 )
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_seal: EVP_EncryptUpdate failed" );
      int ciphertext_len = out_len;

      if ( EVP_EncryptFinal_ex( ctx,
                                reinterpret_cast<unsigned char*>( ciphertext.data() ) + out_len,
                                &out_len ) != 1 )
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_seal: EVP_EncryptFinal_ex failed" );
      ciphertext_len += out_len;
      ciphertext.resize( ciphertext_len );

      std::array<unsigned char, 16> tag;
      if ( EVP_CIPHER_CTX_ctrl( ctx, EVP_CTRL_GCM_GET_TAG, 16, tag.data() ) != 1 )
         FC_THROW_EXCEPTION( fc::exception, "pq_gcm_seal: get tag failed" );
      EVP_CIPHER_CTX_free( ctx );

      // Total wire length = 4 (length prefix) + 12 (nonce) + ct + 16 (tag).
      const std::size_t total_len = 4 + 12 + ciphertext.size() + 16;
      const std::size_t write_buffer_length = 4096 + 4 + 12 + 16;
      if (!_write_buffer)
         _write_buffer.reset(new char[write_buffer_length], [](char* p){ delete[] p; });

      // Write: length prefix || nonce || ciphertext || tag
      char* ptr = _write_buffer.get();
      ptr[0] = (char)( len & 0xFF );
      ptr[1] = (char)(( len >> 8 ) & 0xFF );
      ptr[2] = (char)(( len >> 16 ) & 0xFF );
      ptr[3] = (char)(( len >> 24 ) & 0xFF );
      ptr += 4;
      memcpy( ptr, nonce.data(), 12 );
      ptr += 12;
      memcpy( ptr, ciphertext.data(), ciphertext.size() );
      ptr += ciphertext.size();
      memcpy( ptr, tag.data(), 16 );

      _sock.write( _write_buffer, total_len );
      _send_nonce_counter++;
      return len; // return plaintext length, not wire length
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
  // Derive directional keys via HKDF-SHA-384 with distinct info labels
  // (R4-PT-03 / GLM F17 / R4-PT-07: key separation between send, recv,
  // and confirmation so the same session secret never reuses a key+
  // nonce pair across directions).
  std::vector<char> ikm( pq_secret.data(), pq_secret.data() + 32 );
  const char* send_label  = "BTS-PQ-P2P/send-record-key";
  const char* recv_label  = "BTS-PQ-P2P/recv-record-key";
  const char* confirm_label = "BTS-PQ-P2P/confirm-key";
  std::vector<char> send_info( send_label, send_label + std::strlen( send_label ) );
  std::vector<char> recv_info( recv_label, recv_label + std::strlen( recv_label ) );
  std::vector<char> confirm_info( confirm_label, confirm_label + std::strlen( confirm_label ) );
  std::vector<char> send_key_vec  = fc::hkdf_sha384( ikm, {}, send_info, 32 );
  std::vector<char> recv_key_vec  = fc::hkdf_sha384( ikm, {}, recv_info, 32 );
  std::vector<char> confirm_key_vec = fc::hkdf_sha384( ikm, {}, confirm_info, 32 );

  memcpy( _pq_send_key.data(), send_key_vec.data(), 32 );
  memcpy( _pq_recv_key.data(), recv_key_vec.data(), 32 );
  memcpy( _pq_confirm_key.data(), confirm_key_vec.data(), 32 );

  // Store the raw session secret for deferred rekey / confirmation.
  memcpy( _pq_session_secret.data(), pq_secret.data(), 32 );
  _pq_session_secret_set = true;

  // Reset nonce counters for the new session.
  _send_nonce_counter = 0;
  _recv_nonce_counter = 0;

  // Switch to PQ AES-256-GCM record layer.
  _using_pq_gcm = true;

  ilog( "PQ session key rekey completed: directional send/recv and confirmation keys derived via HKDF-SHA-384" );
}

void stcp_socket::set_pq_session_secret( const std::array<unsigned char, 32>& pq_secret )
{
  // Store the raw session secret without switching to GCM yet.
  // Rekey is deferred until both peers have confirmed the session key (R4-PT-05).
  memcpy( _pq_session_secret.data(), pq_secret.data(), 32 );
  _pq_session_secret_set = true;

  ilog( "PQ session secret stored; rekey deferred until mutual confirmation" );
}


}} // namespace graphene::net