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
#include <fc/network/tcp_socket.hpp>
#include <fc/crypto/aes.hpp>
#include <fc/crypto/aes_gcm.hpp>
#include <fc/crypto/elliptic.hpp>
#include <array>
#include <cstdint>
#include <vector>

namespace graphene { namespace net {

/**
 *  Uses ECDH to negotiate a aes key for communicating
 *  with other nodes on the network.
 */
class stcp_socket : public virtual fc::iostream
{
  public:
    stcp_socket();
    ~stcp_socket();
    fc::tcp_socket&  get_socket() { return _sock; }
    void             accept();

    void             connect_to( const fc::ip::endpoint& remote_endpoint );
    void             bind( const fc::ip::endpoint& local_endpoint );

    virtual size_t   readsome( char* buffer, size_t max );
    virtual size_t   readsome( const std::shared_ptr<char>& buf, size_t len, size_t offset );
    virtual bool     eof()const;

    virtual size_t   writesome( const char* buffer, size_t len );
    virtual size_t   writesome( const std::shared_ptr<const char>& buf, size_t len, size_t offset );

    virtual void     flush();
    virtual void     close();

    using istream::get;
    void             get( char& c ) { read( &c, 1 ); }
    fc::sha512       get_shared_secret() const { return _shared_secret; }

    /// Rekey the socket with a PQ-derived session secret (32 bytes).
    /// Replaces the current AES-256-CBC keys with AES-256-GCM keys derived from the
    /// PQ session secret established by the bidirectional KEM handshake.
    /// After rekey, all records are encrypted with AES-256-GCM using per-record
    /// nonces derived from an incrementing counter.
    /// @param is_initiator true if this peer is the connection initiator (affects key derivation labels).
    void rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret, bool is_initiator );

    /// Store the PQ session secret without switching to GCM yet.
    /// Used to defer rekey until both peers have confirmed the session key.
    void set_pq_session_secret( const std::array<unsigned char, 32>& pq_secret );

    /// Returns the stored PQ session secret (for deferred rekey after confirmation).
    const std::array<unsigned char, 32>& get_pq_session_secret() const { return _pq_session_secret; }
    bool has_pq_session_secret_stored() const { return _pq_session_secret_set; }

    /// Returns true if the socket has been rekeyed with a PQ session secret.
    bool has_pq_session_secret() const { return _using_pq_gcm; }

    /// Returns the PQ send record key (for key confirmation HMAC verification).
    const std::array<unsigned char, 32>& get_pq_send_key() const { return _pq_send_key; }

    /// Returns the PQ recv record key.
    const std::array<unsigned char, 32>& get_pq_recv_key() const { return _pq_recv_key; }

    /// Returns the PQ confirmation key (for HMAC-SHA-384 key confirmation).
    const std::array<unsigned char, 32>& get_pq_confirm_key() const { return _pq_confirm_key; }
  private:
    void do_key_exchange();

    fc::sha512           _shared_secret;
    fc::ecc::private_key _priv_key;
    fc::tcp_socket       _sock;
    fc::aes_encoder      _send_aes;
    fc::aes_decoder      _recv_aes;
    std::shared_ptr<char> _read_buffer;
    std::shared_ptr<char> _write_buffer;
#ifndef NDEBUG
    bool _read_buffer_in_use;
    bool _write_buffer_in_use;
#endif
    // PQ AES-256-GCM record layer (active after rekey_with_pq_secret).
    // Directional keys: separate keys for send and recv to avoid GCM nonce
    // reuse across directions (GLM F17).
    std::array<unsigned char, 32> _pq_send_key;
    std::array<unsigned char, 32> _pq_recv_key;
    // PQ HMAC-SHA-384 confirmation key (active after rekey_with_pq_secret).
    std::array<unsigned char, 32> _pq_confirm_key;
    // Stored PQ session secret for deferred rekey after mutual confirmation (R4-PT-05).
    std::array<unsigned char, 32> _pq_session_secret;
    bool                          _pq_session_secret_set = false;
    uint64_t                      _send_nonce_counter = 0;
    uint64_t                      _recv_nonce_counter = 0;
    bool                          _using_pq_gcm = false;
    // Buffer for leftover plaintext when GCM record > caller's buffer.
    std::vector<char>             _pq_read_plaintext_buffer;
    // Buffer for leftover plaintext in legacy AES-CBC framing (P2P-11-004).
    std::vector<char>             _legacy_read_plaintext_buffer;
};

typedef std::shared_ptr<stcp_socket> stcp_socket_ptr;

} } // graphene::net