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
#include <fc/thread/thread.hpp>
#include <fc/thread/mutex.hpp>
#include <fc/thread/scoped_lock.hpp>
#include <fc/thread/future.hpp>
#include <fc/log/logger.hpp>
#include <fc/io/enum_type.hpp>
#include <fc/crypto/hmac.hpp>
#include <algorithm>

#include <graphene/net/message_oriented_connection.hpp>
#include <graphene/net/stcp_socket.hpp>
#include <graphene/net/config.hpp>
#include <graphene/net/core_messages.hpp>

#include <atomic>

#ifdef DEFAULT_LOGGER
# undef DEFAULT_LOGGER
#endif
#define DEFAULT_LOGGER "p2p"

#ifndef NDEBUG
# define VERIFY_CORRECT_THREAD() assert(_thread->is_current())
#else
# define VERIFY_CORRECT_THREAD() do {} while (0)
#endif

namespace graphene { namespace net {
  namespace detail
  {
    class message_oriented_connection_impl
    {
    private:
      message_oriented_connection* _self;
      message_oriented_connection_delegate *_delegate;
      stcp_socket _sock;
      fc::promise<void>::ptr _ready_for_sending;
      fc::future<void> _read_loop_done;
      uint64_t _bytes_received;
      uint64_t _bytes_sent;

      fc::time_point _connected_time;
      fc::time_point _last_message_received_time;
      fc::time_point _last_message_sent_time;

      std::atomic_bool _send_message_in_progress;
      std::atomic_bool _read_loop_in_progress;
#ifndef NDEBUG
      fc::thread* _thread;
#endif

      void read_loop();
      void start_read_loop();
    public:
      fc::tcp_socket& get_socket();
      void             rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret, bool is_initiator );
      void             rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret );
      void             set_pq_session_secret( const std::array<unsigned char, 32>& pq_secret );
      void accept();
      void connect_to(const fc::ip::endpoint& remote_endpoint);
      void bind(const fc::ip::endpoint& local_endpoint);

      message_oriented_connection_impl(message_oriented_connection* self,
                                       message_oriented_connection_delegate* delegate = nullptr);
      ~message_oriented_connection_impl();

      void send_message(const message& message_to_send);
      void close_connection();
      void destroy_connection();

      uint64_t get_total_bytes_sent() const;
      uint64_t get_total_bytes_received() const;

      fc::time_point get_last_message_sent_time() const;
      fc::time_point get_last_message_received_time() const;
      fc::time_point get_connection_time() const { return _connected_time; }
      fc::sha512 get_shared_secret() const;
    };

    message_oriented_connection_impl::message_oriented_connection_impl(message_oriented_connection* self,
                                                                       message_oriented_connection_delegate* delegate)
    : _self(self),
      _delegate(delegate),
      _ready_for_sending(fc::promise<void>::create()),
      _bytes_received(0),
      _bytes_sent(0),
      _send_message_in_progress(false),
      _read_loop_in_progress(false)
#ifndef NDEBUG
      ,_thread(&fc::thread::current())
#endif
    {
    }
    message_oriented_connection_impl::~message_oriented_connection_impl()
    {
      VERIFY_CORRECT_THREAD();
      destroy_connection();
    }

    fc::tcp_socket& message_oriented_connection_impl::get_socket()
    {
      VERIFY_CORRECT_THREAD();
      return _sock.get_socket();
    }

    void message_oriented_connection_impl::accept()
    {
      VERIFY_CORRECT_THREAD();
      _sock.accept();
      assert(!_read_loop_done.valid()); // check to be sure we never launch two read loops
      _read_loop_done = fc::async([=](){ read_loop(); }, "message read_loop");
      _ready_for_sending->set_value();
    }

    void message_oriented_connection_impl::connect_to(const fc::ip::endpoint& remote_endpoint)
    {
      VERIFY_CORRECT_THREAD();
      _sock.connect_to(remote_endpoint);
      assert(!_read_loop_done.valid()); // check to be sure we never launch two read loops
      _read_loop_done = fc::async([=](){ read_loop(); }, "message read_loop");
      _ready_for_sending->set_value();
    }

    void message_oriented_connection_impl::bind(const fc::ip::endpoint& local_endpoint)
    {
      VERIFY_CORRECT_THREAD();
      _sock.bind(local_endpoint);
    }

    class no_parallel_execution_guard final
    {
      std::atomic_bool* _flag;
    public:
      explicit no_parallel_execution_guard(std::atomic_bool* flag) : _flag(flag)
      {
         bool expected = false;
         FC_ASSERT( flag->compare_exchange_strong( expected, true ), "Only one thread at time can visit it");
      }
      ~no_parallel_execution_guard()
      {
         *_flag = false;
      }
    };

    void message_oriented_connection_impl::read_loop()
    {
      VERIFY_CORRECT_THREAD();
      // Legacy header is 8 bytes (size + msg_type). No version byte in frame.
      // Protocol version negotiated via hello user_data (pq_version).
      const int LEGACY_HEADER_SIZE = 8;

      no_parallel_execution_guard guard( &_read_loop_in_progress );

      _connected_time = fc::time_point::now();

      fc::oexception exception_to_rethrow;
      bool call_on_connection_closed = false;
      bool io_error = false;

      try
      {
        message m;
        while( true )
        {
          try {
            if( !_sock.has_pq_session_secret() )
            {
               // Legacy raw CBC path (upstream 88a152d7): stcp_socket::readsome
               // asserts len > 0 && len % 16 == 0 and reads a raw CBC stream
               // with no per-frame header. Sender pads TOTAL (header + payload)
               // to 16-byte boundary. Read first 16-byte block (header + up to
               // 8 bytes of payload), parse header, then read remaining padded
               // bytes. Total wire bytes = 16 * ceil((8 + payload_size)/16).
               char first_block[16];
               _sock.read( first_block, 16 );
               _bytes_received += 16;

               memcpy( (char*)&m, first_block, LEGACY_HEADER_SIZE );
               uint32_t payload_size = m.size.value();
               FC_ASSERT( payload_size <= MAX_MESSAGE_SIZE, "", ("payload_size",payload_size)("MAX_MESSAGE_SIZE",MAX_MESSAGE_SIZE) );

               uint32_t padded_total = 16 * ( ( 8 + payload_size + 15 ) / 16 );
               m.data.resize( payload_size );

               // Copy payload bytes already in first block (bytes 8-15)
               uint32_t payload_in_first = std::min<uint32_t>( 8u, payload_size );
               memcpy( m.data.data(), first_block + LEGACY_HEADER_SIZE, payload_in_first );

               // Read remaining padded bytes (always 16-byte aligned)
               uint32_t remaining = padded_total > 16 ? padded_total - 16 : 0;
               if( remaining > 0 )
               {
                  _sock.read( m.data.data() + payload_in_first, remaining );
                  _bytes_received += remaining;
               }
            }
            else
            {
               // GCM mode: read 8-byte header then exact payload
               char header_buffer[LEGACY_HEADER_SIZE];
               _sock.read( header_buffer, LEGACY_HEADER_SIZE );
               _bytes_received += LEGACY_HEADER_SIZE;

               memcpy( (char*)&m, header_buffer, LEGACY_HEADER_SIZE );
               uint32_t payload_size = m.size.value();
               FC_ASSERT( payload_size <= MAX_MESSAGE_SIZE, "", ("payload_size",payload_size)("MAX_MESSAGE_SIZE",MAX_MESSAGE_SIZE) );

               uint32_t bytes_to_read = payload_size;
               m.data.resize( bytes_to_read );
               if( bytes_to_read > 0 )
               {
                  _sock.read( m.data.data(), bytes_to_read );
                  _bytes_received += bytes_to_read;
               }
            }
          }
          catch( const fc::canceled_exception& ) { throw; }
          catch( const fc::eof_exception& ) { throw; }

          _last_message_received_time = fc::time_point::now();

          try
          {
            // Handle PQ key confirmation message locally (don't forward to delegate)
            if( m.msg_type.value() == static_cast<uint32_t>(pq_key_confirmation_message_type) )
            {
              try
              {
                const auto& confirm_msg = m.as<pq_key_confirmation_message>();
                // Basic check: session secret must be stored.
                if( !_sock.has_pq_session_secret_stored() )
                {
                   // Unexpected confirmation before session secret established.
                   wlog( "Unexpected PQ key confirmation received — closing connection" );
                   _self->close_connection();
                   FC_THROW_EXCEPTION( fc::exception, "Unexpected PQ key confirmation" );
                }
                // Delegate handles full HMAC verification with role and transcript binding.
                // Pass the confirmation data for verification.
                _delegate->on_pq_key_confirmation_received( _self, confirm_msg.confirmation );
                // R4-PT-05 / F6: confirmation is the last legacy record. Wait for the
                // send task to rekey to GCM before looping back into the read path so
                // the peer's first GCM record is not consumed as AES-CBC ciphertext.
                if( !_sock.has_pq_session_secret() )
                {
                  const fc::time_point deadline = fc::time_point::now() + fc::seconds(10);
                  while( !_sock.has_pq_session_secret() &&
                         !_sock.eof() &&
                         fc::time_point::now() < deadline )
                  {
                    fc::usleep( fc::milliseconds(1) );
                  }
                  if( !_sock.has_pq_session_secret() )
                  {
                    wlog( "Timed out waiting for PQ rekey after key confirmation" );
                    _self->close_connection();
                    FC_THROW_EXCEPTION( fc::exception, "PQ rekey timeout after confirmation" );
                  }
                }
               }
               catch( const fc::exception& e )
               {
                 wlog( "Failed to process PQ key confirmation: ${e}", ("e", e.to_detail_string()) );
                 _self->close_connection();
                 throw;
               }
            }
            else
            {
              // message handling errors are warnings...
              _delegate->on_message(_self, m);
            }
          }
          /// Dedicated catches needed to distinguish from general fc::exception
          catch ( const fc::canceled_exception& e ) { throw; }
          catch ( const fc::eof_exception& e ) { throw; }
          catch ( const fc::exception& e)
          {
            /// Here loop should be continued so exception should be just caught locally.
            wlog( "message transmission failed ${er}", ("er", e.to_detail_string() ) );
            throw;
          }
        }
      }
      catch ( const fc::canceled_exception& e )
      {
        if( io_error )
        {
          wlog( "disconnected on io error ${e}", ("e", e.to_detail_string() ) );
          call_on_connection_closed = true;
          exception_to_rethrow = fc::unhandled_exception(FC_LOG_MESSAGE(warn, "disconnected on io error: ${e}",
                                                         ("e", e.to_detail_string())));
        }
        else
        {
          wlog( "caught a canceled_exception in read_loop.  this should mean we're in the process of deleting "
                "this object already, so there's no need to notify the delegate: ${e}",
                ("e", e.to_detail_string() ) );
          throw;
        }
      }
      catch ( const fc::eof_exception& e )
      {
        wlog( "disconnected ${e}", ("e", e.to_detail_string() ) );
        call_on_connection_closed = true;
      }
      catch ( const fc::exception& e )
      {
        elog( "disconnected ${er}", ("er", e.to_detail_string() ) );
        call_on_connection_closed = true;
        exception_to_rethrow = fc::unhandled_exception(FC_LOG_MESSAGE(warn, "disconnected: ${e}", ("e", e.to_detail_string())));
      }
      catch ( const std::exception& e )
      {
        elog( "disconnected ${er}", ("er", e.what() ) );
        call_on_connection_closed = true;
        exception_to_rethrow = fc::unhandled_exception(FC_LOG_MESSAGE(warn, "disconnected: ${e}", ("e", e.what())));
      }
      catch ( ... )
      {
        elog( "unexpected exception" );
        call_on_connection_closed = true;
        exception_to_rethrow = fc::unhandled_exception(FC_LOG_MESSAGE(warn, "disconnected: ${e}", ("e", fc::except_str())));
      }

      if (call_on_connection_closed)
        _delegate->on_connection_closed(_self);

      if (exception_to_rethrow)
        throw *exception_to_rethrow;
    }

    void message_oriented_connection_impl::send_message(const message& message_to_send)
    {
      VERIFY_CORRECT_THREAD();
#if 0 // this gets too verbose
#ifndef NDEBUG
      fc::optional<fc::ip::endpoint> remote_endpoint;
      if (_sock.get_socket().is_open())
        remote_endpoint = _sock.get_socket().remote_endpoint();
      struct scope_logger {
        const fc::optional<fc::ip::endpoint>& endpoint;
        scope_logger(const fc::optional<fc::ip::endpoint>& endpoint) : endpoint(endpoint) { dlog("entering message_oriented_connection::send_message() for peer ${endpoint}", ("endpoint", endpoint)); }
        ~scope_logger() { dlog("leaving message_oriented_connection::send_message() for peer ${endpoint}", ("endpoint", endpoint)); }
      } send_message_scope_logger(remote_endpoint);
#endif
#endif
      no_parallel_execution_guard guard( &_send_message_in_progress );
      _ready_for_sending->wait();

      try
      {
        size_t size_of_message_and_header = sizeof(message_header) + message_to_send.size.value();
        if( message_to_send.size.value() > MAX_MESSAGE_SIZE )
           elog("Trying to send a message larger than MAX_MESSAGE_SIZE. This probably won't work...");

        if( _sock.has_pq_session_secret() )
        {
          std::vector<char> plaintext( size_of_message_and_header );
          memcpy( plaintext.data(), (const char*)&message_to_send, sizeof(message_header) );
          memcpy( plaintext.data() + sizeof(message_header), message_to_send.data.data(),
                  message_to_send.size.value() );
          _sock.writesome( plaintext.data(), plaintext.size() );
          _sock.flush();
          _bytes_sent += plaintext.size();
        }
        else
        {
          //pad the message we send to a multiple of 16 bytes
          size_t size_with_padding = 16 * ((size_of_message_and_header + 15) / 16);
          std::vector<char> padded_message( size_with_padding );

          memcpy( padded_message.data(), (const char*)&message_to_send, sizeof(message_header) );
          memcpy( padded_message.data() + sizeof(message_header), message_to_send.data.data(),
                  message_to_send.size.value() );
          char* padding_space = padded_message.data() + sizeof(message_header) + message_to_send.size.value();
          memset(padding_space, 0, size_with_padding - size_of_message_and_header);
          _sock.write( padded_message.data(), size_with_padding );
          _sock.flush();
          _bytes_sent += size_with_padding;
        }
        _last_message_sent_time = fc::time_point::now();
      } FC_RETHROW_EXCEPTIONS( warn, "unable to send message" )
    }

    void message_oriented_connection_impl::close_connection()
    {
      VERIFY_CORRECT_THREAD();
      _sock.close();
    }

    void message_oriented_connection_impl::destroy_connection()
    {
      VERIFY_CORRECT_THREAD();

      fc::optional<fc::ip::endpoint> remote_endpoint;
      if (_sock.get_socket().is_open())
        remote_endpoint = _sock.get_socket().remote_endpoint();
      ilog( "in destroy_connection() for ${endpoint}", ("endpoint", remote_endpoint) );

      if (_send_message_in_progress)
        elog("Error: message_oriented_connection is being destroyed while a send_message is in progress.  "
             "The task calling send_message() should have been canceled already");
      assert(!_send_message_in_progress);

      try
      {
        _read_loop_done.cancel_and_wait(__FUNCTION__);
      }
      catch ( const fc::exception& e )
      {
        wlog( "Exception thrown while canceling message_oriented_connection's read_loop, ignoring: ${e}", ("e",e) );
      }
      catch (...)
      {
        wlog( "Exception thrown while canceling message_oriented_connection's read_loop, ignoring" );
      }
      _ready_for_sending->set_exception( std::make_shared<fc::canceled_exception>() );
    }

    uint64_t message_oriented_connection_impl::get_total_bytes_sent() const
    {
      VERIFY_CORRECT_THREAD();
      return _bytes_sent;
    }

    uint64_t message_oriented_connection_impl::get_total_bytes_received() const
    {
      VERIFY_CORRECT_THREAD();
      return _bytes_received;
    }

    fc::time_point message_oriented_connection_impl::get_last_message_sent_time() const
    {
      VERIFY_CORRECT_THREAD();
      return _last_message_sent_time;
    }

    fc::time_point message_oriented_connection_impl::get_last_message_received_time() const
    {
      VERIFY_CORRECT_THREAD();
      return _last_message_received_time;
    }

    fc::sha512 message_oriented_connection_impl::get_shared_secret() const
    {
      VERIFY_CORRECT_THREAD();
      return _sock.get_shared_secret();
    }

    void message_oriented_connection_impl::rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret, bool is_initiator )
    {
      VERIFY_CORRECT_THREAD();
      _sock.rekey_with_pq_secret( pq_secret, is_initiator );
    }

    void message_oriented_connection_impl::rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret )
    {
      // Backward compatibility — assume false (responder).
      rekey_with_pq_secret( pq_secret, false );
    }

    void message_oriented_connection_impl::set_pq_session_secret( const std::array<unsigned char, 32>& pq_secret )
    {
      VERIFY_CORRECT_THREAD();
      _sock.set_pq_session_secret( pq_secret );
    }

  } // end namespace graphene::net::detail


  message_oriented_connection::message_oriented_connection(message_oriented_connection_delegate* delegate) :
    my( std::make_unique<detail::message_oriented_connection_impl>(this, delegate) )
  {
  }

  message_oriented_connection::~message_oriented_connection()
  {
  }

  fc::tcp_socket& message_oriented_connection::get_socket()
  {
    return my->get_socket();
  }

  void message_oriented_connection::accept()
  {
    my->accept();
  }

  void message_oriented_connection::connect_to(const fc::ip::endpoint& remote_endpoint)
  {
    my->connect_to(remote_endpoint);
  }

  void message_oriented_connection::bind(const fc::ip::endpoint& local_endpoint)
  {
    my->bind(local_endpoint);
  }

  void message_oriented_connection::send_message(const message& message_to_send)
  {
    my->send_message(message_to_send);
  }

  void message_oriented_connection::close_connection()
  {
    my->close_connection();
  }

  void message_oriented_connection::destroy_connection()
  {
    my->destroy_connection();
  }

  uint64_t message_oriented_connection::get_total_bytes_sent() const
  {
    return my->get_total_bytes_sent();
  }

  uint64_t message_oriented_connection::get_total_bytes_received() const
  {
    return my->get_total_bytes_received();
  }

  fc::time_point message_oriented_connection::get_last_message_sent_time() const
  {
    return my->get_last_message_sent_time();
  }

  fc::time_point message_oriented_connection::get_last_message_received_time() const
  {
    return my->get_last_message_received_time();
  }
  fc::time_point message_oriented_connection::get_connection_time() const
  {
    return my->get_connection_time();
  }
  fc::sha512 message_oriented_connection::get_shared_secret() const
  {
    return my->get_shared_secret();
  }

  void message_oriented_connection::rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret, bool is_initiator )
  {
    my->rekey_with_pq_secret( pq_secret, is_initiator );
  }

  void message_oriented_connection::rekey_with_pq_secret( const std::array<unsigned char, 32>& pq_secret )
  {
    my->rekey_with_pq_secret( pq_secret );
  }

  void message_oriented_connection::set_pq_session_secret( const std::array<unsigned char, 32>& pq_secret )
  {
    my->set_pq_session_secret( pq_secret );
  }

} } // end namespace graphene::net
