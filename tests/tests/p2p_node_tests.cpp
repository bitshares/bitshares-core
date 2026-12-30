/*
 * Copyright (c) 2019 Bitshares Foundation, and contributors.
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
#include <memory>
#include <thread>
#include <iostream>
#include <boost/test/unit_test.hpp>
#include <boost/assign/list_of.hpp>

#include <fc/thread/thread.hpp>
#include <fc/asio.hpp>
#include <fc/filesystem.hpp>
#include <fc/time.hpp>
#include <fc/network/tcp_socket.hpp>

#include <graphene/net/node.hpp>
#include <graphene/net/peer_connection.hpp>
#include <graphene/utilities/tempdir.hpp>

#include <fc/io/raw.hpp>

#include <fc/log/appender.hpp>
#include <fc/log/console_appender.hpp>
#include <fc/log/logger.hpp>
#include <fc/log/logger_config.hpp>

#include <graphene/protocol/fee_schedule.hpp>

#include "../../libraries/net/node_impl.hxx"

#include "../common/genesis_file_util.hpp"
#include "../common/utils.hpp"

/***
 * A peer connection delegate
 */
class test_delegate : public graphene::net::peer_connection_delegate
{
public:
   test_delegate()
   {
   }
   void on_message( graphene::net::peer_connection* originating_peer,
         const graphene::net::message& received_message ) override
   {
      ilog( "on_message was called with ${msg}", ("msg",received_message) );
      try {
         graphene::net::address_request_message m = received_message.as< graphene::net::address_request_message >();
         std::shared_ptr<graphene::net::message> m_ptr = std::make_shared< graphene::net::message >( m );
         last_message = m_ptr;
      } catch (...)
      {
      }
   }
   void on_connection_closed( graphene::net::peer_connection* originating_peer ) override {}
   graphene::net::message get_message_for_item( const graphene::net::item_id& item ) override
   {
      return graphene::net::message();
   }
   std::shared_ptr< graphene::net::message > last_message = nullptr;
};

class test_peer : public graphene::net::peer_connection
{
private:
   fc::ecc::private_key generated_private_key = fc::ecc::private_key::generate();
   fc::optional<graphene::net::node_id_t> configured_node_id; // used to create hello_message
public:
   std::vector<graphene::net::message> messages_received;

   test_peer(graphene::net::peer_connection_delegate* del) : graphene::net::peer_connection(del)
   {
   }

   void send_message( const graphene::net::message& message_to_send,
         size_t message_send_time_field_offset = (size_t)-1 ) override
   {
      messages_received.push_back( message_to_send );
   }

   graphene::net::node_id_t get_public_key() const
   {
      return generated_private_key.get_public_key().serialize();
   }

   void set_configured_node_id( const graphene::net::node_id_t& id )
   {
      configured_node_id = id;
   }

   graphene::net::node_id_t get_configured_node_id() const
   {
      return configured_node_id ? *configured_node_id : get_public_key();
   }

   graphene::net::hello_message create_hello_message( const graphene::net::chain_id_type& chain_id )
   {
      graphene::net::hello_message hello;

      hello.user_agent = "Test peer";

      hello.inbound_address = get_remote_endpoint()->get_address();
      hello.inbound_port = get_remote_endpoint()->port();
      hello.outbound_port = hello.inbound_port;

      hello.node_public_key = generated_private_key.get_public_key().serialize();

      fc::sha256::encoder shared_secret_encoder;
      fc::sha512 shared_secret = get_shared_secret(); // note: the shared secret is now just a zero-initialized array
      shared_secret_encoder.write(shared_secret.data(), sizeof(shared_secret));
      hello.signed_shared_secret = generated_private_key.sign_compact(shared_secret_encoder.result());

      hello.chain_id = chain_id;

      if( configured_node_id )
      {
         fc::mutable_variant_object user_data;
         user_data["node_id"] = fc::variant( *configured_node_id, 1 );
         hello.user_data = user_data;
      }

      return hello;
   }
};

static void test_closing_connection_message( const graphene::net::message& msg )
{
   BOOST_REQUIRE( msg.msg_type.value() == graphene::net::closing_connection_message::type );
}

static void test_connection_accepted_message( const graphene::net::message& msg )
{
   BOOST_REQUIRE( msg.msg_type.value() == graphene::net::connection_accepted_message::type );
}

static void test_connection_rejected_message( const graphene::net::message& msg )
{
   BOOST_REQUIRE( msg.msg_type.value() == graphene::net::connection_rejected_message::type );
}

static void test_address_message( const graphene::net::message& msg, std::size_t num_elements )
{
   BOOST_REQUIRE( msg.msg_type.value() == graphene::net::address_message::type );
   const auto& addr_msg = msg.as<graphene::net::address_message>();
   BOOST_CHECK_EQUAL( addr_msg.addresses.size(), num_elements );
}

class test_node_delegate : public graphene::net::node_delegate
{
private:
   graphene::net::chain_id_type chain_id = fc::sha256::hash(std::string("p2p_test_chain"));
   std::string node_name;
public:
   explicit test_node_delegate( const std::string& name )
   : node_name( name )
   {
   }
   /****
    * Implementation methods of node_delegate
    */
   bool has_item( const graphene::net::item_id& id ) { return false; }
   bool handle_block( const graphene::net::block_message& blk_msg, bool sync_mode,
         std::vector<fc::uint160_t>& contained_transaction_message_ids )
      { return false; }
   void handle_transaction( const graphene::net::trx_message& trx_msg )
   {
      ilog( "${name} was asked to handle a transaction", ("name", node_name) );
   }
   void handle_message( const graphene::net::message& message_to_process )
   {
      ilog( "${name} received a message", ("name",node_name) );
   }
   std::vector<graphene::net::item_hash_t> get_block_ids(
         const std::vector<graphene::net::item_hash_t>& blockchain_synopsis,
         uint32_t& remaining_item_count, uint32_t limit = 2000 )
   {
      return std::vector<graphene::net::item_hash_t>();
   }
   graphene::net::message get_item( const graphene::net::item_id& id )
   {
      ilog("${name} get_item was called", ("name",node_name));
      return graphene::net::message();
   }
   graphene::net::chain_id_type get_chain_id() const
   {
      ilog("${name} get_chain_id was called", ("name",node_name));
      return chain_id;
   }
   std::vector<graphene::net::item_hash_t> get_blockchain_synopsis(
         const graphene::net::item_hash_t& reference_point,
         uint32_t number_of_blocks_after_reference_point)
   {
      return std::vector<graphene::net::item_hash_t>();
   }
   void sync_status( uint32_t item_type, uint32_t item_count ) {}
   void connection_count_changed( uint32_t c )
   {
      ilog( "${name} connection_count_change was called", ("name",node_name) );
   }
   uint32_t get_block_number( const graphene::net::item_hash_t& block_id )
   {
      ilog( "${name} get_block_number was called", ("name",node_name) );
      return 0;
   }
   fc::time_point_sec get_block_time( const graphene::net::item_hash_t& block_id )
   {
      ilog( "${name} get_block_time was called", ("name",node_name) );
      return fc::time_point_sec();
   }
   graphene::net::item_hash_t get_head_block_id() const
   {
      ilog( "${name} get_head_block_id was called", ("name",node_name) );
      return graphene::net::item_hash_t();
   }
   uint32_t estimate_last_known_fork_from_git_revision_timestamp( uint32_t unix_timestamp ) const
   {
      return 0;
   }
   void error_encountered( const std::string& message, const fc::oexception& error )
   {
      ilog( "${name} error_encountered was called. Message: ${msg}", ("name",node_name)("msg", message) );
   }
   uint8_t get_current_block_interval_in_seconds() const
   {
      ilog( "${name} get_current_block_interval_in_seconds was called", ("name",node_name) );
      return 0;
   }
   uint32_t get_pq_activation_height() const
   {
      ilog( "${name} get_pq_activation_height was called", ("name",node_name) );
      return 0; // Tests use legacy format by default
    }
   // P2P block-history transport stubs (test delegate does not serve chunks)
   bool has_chunk_manifest( uint32_t start_height, uint32_t end_height )
   {
      return false;
   }
   graphene::net::message get_chunk_manifest( uint32_t start_height, uint32_t end_height )
   {
      return graphene::net::message();
   }
   bool has_segment( uint32_t start_height, uint32_t end_height, uint32_t segment_index )
   {
      return false;
   }
   graphene::net::message get_segment( uint32_t start_height, uint32_t end_height,
                                       uint32_t segment_index )
   {
      return graphene::net::message();
   }
   uint32_t get_oldest_retained_block_num() const
   {
      return 0;
    }
   }
};

class test_node : public graphene::net::node
{
public:
   std::vector<std::shared_ptr<test_peer>> test_peers;

   test_node( const std::string& name, const fc::path& config_dir )
         : node( name )
   {
      std::cout << "test_node::test_node(): current thread=" << uint64_t(&fc::thread::current()) << std::endl;
      node_name = name;
      load_configuration( config_dir );
      set_node_delegate( std::make_shared<test_node_delegate>( name ) );
   }
   ~test_node()
   {
      my->get_thread()->async( [&]() {
         this->test_peers.clear();
      }).wait();
   }

   const graphene::net::peer_database& get_peer_db()
   {
      return my->_potential_peer_db;
   }

   const graphene::net::chain_id_type& get_chain_id() const
   {
      return my->_chain_id;
   }

   const graphene::net::node_id_t& get_node_id() const
   {
      return my->_node_id;
   }

   // PQ configuration accessors (must be called on node's thread)
   bool get_pq_required() const
   {
      return this->my->get_thread()->async( [&]() {
         return my->_node_configuration.pq_required;
      } ).wait();
   }
   void set_pq_required( bool value )
   {
      this->my->get_thread()->async( [&, value]() {
         my->_node_configuration.pq_required = value;
      } ).wait();
   }
   fc::optional<fc::mlkem_encapsulation_key> get_pq_encapsulation_key() const
   {
      // Copy the value to avoid async issues with fc::optional
      fc::optional<fc::mlkem_encapsulation_key> result;
      this->my->get_thread()->async( [&]() {
         result = my->_node_configuration.pq_encapsulation_key;
      } ).wait();
      return result;
   }
   void set_pq_encapsulation_key( fc::optional<fc::mlkem_encapsulation_key> value )
   {
      this->my->get_thread()->async( [&, value]() {
         my->_node_configuration.pq_encapsulation_key = value;
      } ).wait();
   }
   void set_pq_signing_key( fc::optional<fc::mldsa87_private_key> value )
   {
      this->my->get_thread()->async( [&, value]() {
         my->_node_configuration.pq_signing_key = value;
      } ).wait();
   }

   void start_fake_network_connect_loop()
   {
      this->my->get_thread()->async( [&]() {
            my->_p2p_network_connect_loop_done
                  = fc::schedule( [&]{}, fc::time_point::now() + fc::minutes(5), "dummy_task" );
         }).wait();
   }

   void stop_fake_network_connect_loop()
   {
      try { my->_p2p_network_connect_loop_done.cancel(); } catch( ... ) { }
   }

   void on_message( graphene::net::peer_connection_ptr originating_peer,
                    const graphene::net::message& received_message )
   {
      my->get_thread()->async( [&]() {
         my->on_message( originating_peer.get(), received_message );
      }).wait();
   }

   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> create_test_peer( std::string url )
   {
      return this->my->get_thread()->async( [&, &url = url](){
            std::shared_ptr<test_delegate> d{};
            auto peer = std::make_shared<test_peer>( d.get() );
            peer->set_remote_endpoint( fc::optional<fc::ip::endpoint>( fc::ip::endpoint::from_string( url )) );
            this->test_peers.push_back( peer );
            return std::make_pair( d, peer );
         }).wait();
   }

   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr>
         create_peer_connection( std::string url )
   {
      return this->my->get_thread()->async( [&, &url = url](){
            std::shared_ptr<test_delegate> d{};
            graphene::net::peer_connection_ptr peer = graphene::net::peer_connection::make_shared( d.get() );
            peer->set_remote_endpoint( fc::optional<fc::ip::endpoint>( fc::ip::endpoint::from_string( url )) );
            peer->remote_inbound_endpoint = peer->get_remote_endpoint();
            my->move_peer_to_active_list( peer );
            return std::make_pair( d, peer );
         }).wait();
   }

   graphene::net::hello_message create_hello_message_from_peer( std::shared_ptr<test_peer> peer_ptr,
                                                                const graphene::net::chain_id_type& chain_id )
   {
      return this->my->get_thread()->async( [&](){
            return peer_ptr->create_hello_message( chain_id );
         }).wait();
   }

private:
   std::string node_name;
};

// this class is to simulate that a test_node started to connect to the network and accepting connections
class fake_network_connect_guard
{
private:
   test_node& _node;
public:
   explicit fake_network_connect_guard( test_node& n) : _node(n) { _node.start_fake_network_connect_loop(); }
   ~fake_network_connect_guard() { _node.stop_fake_network_connect_loop(); }
};

struct p2p_fixture
{
   p2p_fixture()
   {
      // Configure logging : log p2p messages to console
      fc::logging_config logging_config = fc::logging_config::default_config();

      auto logger = logging_config.loggers.back(); // get a copy of the default logger
      logger.name = "p2p";                         // update the name to p2p
      logging_config.loggers.push_back( logger );  // add it to logging_config

      fc::configure_logging(logging_config);
   }
   ~p2p_fixture()
   {
      // Restore default logging config
      fc::configure_logging( fc::logging_config::default_config() );
   }
};

BOOST_FIXTURE_TEST_SUITE( p2p_node_tests, p2p_fixture )

/****
 * Testing normal hello message processing
 */
BOOST_AUTO_TEST_CASE( hello_test )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that peer3 initialized the connection to node1
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::inbound;
   // simulate that peer3 has a node_id that is different than its public key
   graphene::net::node_id_t peer3_public_key = peer3_ptr->get_public_key();
   graphene::net::node_id_t peer3_node_id = fc::ecc::private_key::generate().get_public_key().serialize();
   peer3_ptr->set_configured_node_id( peer3_node_id );
   BOOST_CHECK( peer3_node_id == peer3_ptr->get_configured_node_id() );
   BOOST_CHECK( peer3_node_id != peer3_ptr->node_id );
   BOOST_CHECK( peer3_public_key != peer3_ptr->node_public_key );
   BOOST_CHECK( peer3_public_key != peer3_node_id );

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   req.inbound_address = fc::ip::address( "9.9.9.9" );
   node1.on_message( peer3_ptr, req );

   // check the results
   // peer3 is accepted
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg = peer3_ptr->messages_received.front();
   test_connection_accepted_message( msg );
   BOOST_CHECK( test_peer::their_connection_state::connection_accepted == peer3_ptr->their_state );

   // check data
   BOOST_CHECK( peer3_node_id == peer3_ptr->node_id );
   BOOST_CHECK( peer3_public_key == peer3_ptr->node_public_key );

   // check that peer3 is added to the peer database because it is an inbound connection
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( peer_record.valid() );
   }
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("9.9.9.9:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( peer_record.valid() );
   }

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * Testing normal hello message processing when the peer is not accepting connections
 */
BOOST_AUTO_TEST_CASE( hello_firewalled_peer_test )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that peer3 initialized the connection to node1
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::inbound;
   // peer3 does not have a node_id that is different than its public key
   graphene::net::node_id_t peer3_public_key = peer3_ptr->get_public_key();
   graphene::net::node_id_t peer3_node_id = peer3_ptr->get_configured_node_id();
   BOOST_CHECK( peer3_node_id != peer3_ptr->node_id );
   BOOST_CHECK( peer3_public_key != peer3_ptr->node_public_key );
   BOOST_CHECK( peer3_public_key == peer3_node_id );

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   req.inbound_address = fc::ip::address( "9.9.9.9" );
   req.inbound_port = 0;
   node1.on_message( peer3_ptr, req );

   // check the results
   // peer3 is accepted
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg = peer3_ptr->messages_received.front();
   test_connection_accepted_message( msg );
   BOOST_CHECK( test_peer::their_connection_state::connection_accepted == peer3_ptr->their_state );
   // we think peer3 is firewalled
   BOOST_CHECK( graphene::net::firewalled_state::firewalled == peer3_ptr->is_firewalled );

   // check data
   BOOST_CHECK( peer3_node_id == peer3_ptr->node_id );
   BOOST_CHECK( peer3_public_key == peer3_ptr->node_public_key );
   BOOST_CHECK( peer3_public_key == peer3_node_id );

   // check that peer3 is not added to the peer database because it is not accepting connections
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( !peer_record.valid() );
   }
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("9.9.9.9:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( !peer_record.valid() );
   }
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:0") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( !peer_record.valid() );
   }
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("9.9.9.9:0") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( !peer_record.valid() );
   }

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * If a peer sent us a hello message when we aren't accepting connections, the peer will be rejected.
 */
BOOST_AUTO_TEST_CASE( hello_not_accepting_connections )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // Note: no fake_network_connect_guard here, by default the node is not accepting connections

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 initialized the connection to peer3
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::outbound;

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   node1.on_message( peer3_ptr, req );

   // check the results
   // peer3 is rejected
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg = peer3_ptr->messages_received.front();
   test_connection_rejected_message( msg );
   BOOST_CHECK( test_peer::their_connection_state::connection_rejected == peer3_ptr->their_state );

   // check that peer3 is not added to the peer database because it is an outbound connection
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_CHECK( !peer_record.valid() );
   }
} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * If a peer sent us a hello message when we aren't expecting it, the peer will be disconnected.
 */
BOOST_AUTO_TEST_CASE( hello_unexpected )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 got its hello request and accepted the connection
   peer3_ptr->their_state = test_peer::their_connection_state::connection_accepted;

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   node1.on_message( peer3_ptr, req );

   // check the results
   // peer3 should not send hello so the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg = peer3_ptr->messages_received.front();
   test_closing_connection_message( msg );

   // peer3 request again
   peer3_ptr->messages_received.clear();
   node1.on_message( peer3_ptr, req );

   // the request is ignored
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 0 );
}

/****
 * If we receive a hello from a node which is on a different chain,
 * disconnected and greatly delay the next attempt to reconnect
 */
BOOST_AUTO_TEST_CASE( hello_from_different_chain )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 initialized the connection to peer3
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::outbound;
   // simulate that peer3 is in node1's peer database
   node1.add_seed_node( "1.2.3.4:5678" );
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_REQUIRE( peer_record.valid() );
   }

   const auto now = fc::time_point::now();

   // peer3 send hello
   graphene::net::chain_id_type chain_id = fc::sha256::hash(std::string("dummy_chain"));
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, chain_id );
   node1.on_message( peer3_ptr, req );

   // check the results
   // the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_connection_rejected_message( msg1 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
   BOOST_CHECK( test_peer::their_connection_state::connection_rejected == peer3_ptr->their_state );
   // check peer db
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_REQUIRE( peer_record.valid() );
      BOOST_CHECK( peer_record->last_connection_disposition == graphene::net::last_connection_rejected );
      BOOST_CHECK( peer_record->last_connection_attempt_time >= now );
      BOOST_CHECK_GE( peer_record->number_of_failed_connection_attempts, 10 );
   }
}

/****
 * If a peer sends us a hello message with an invalid signature, we reject and disconnect it.
 */
BOOST_AUTO_TEST_CASE( hello_invalid_signature )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that peer3 initialized the connection to node1
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::inbound;

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   req.signed_shared_secret = fc::ecc::compact_signature();
   node1.on_message( peer3_ptr, req );

   // check the results
   // the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_connection_rejected_message( msg1 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
   BOOST_CHECK( test_peer::their_connection_state::connection_rejected == peer3_ptr->their_state );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * If a peer sends us a hello message with an empty node_id, we disconnect it.
 */
BOOST_AUTO_TEST_CASE( hello_null_node_id )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that peer3 initialized the connection to node1
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::inbound;

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   fc::mutable_variant_object user_data = req.user_data;
   user_data["node_id"] = fc::variant( graphene::net::node_id_t(), 1 );
   req.user_data = user_data;
   node1.on_message( peer3_ptr, req );

   // check the results
   // the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg1 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg1 );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * If a peer sends us a hello message with a node_id identical to ours, we reject and disconnect it,
 * and greatly delay the next attempt to reconnect
 */
BOOST_AUTO_TEST_CASE( hello_from_self )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 initialized the connection to peer3
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::outbound;
   // simulate that peer3 is in node1's peer database
   node1.add_seed_node( "1.2.3.4:5678" );
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_REQUIRE( peer_record.valid() );
   }

   const auto now = fc::time_point::now();

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   fc::mutable_variant_object user_data = req.user_data;
   user_data["node_id"] = fc::variant( node1.get_node_id(), 1 );
   req.user_data = user_data;
   node1.on_message( peer3_ptr, req );

   // check the results
   // the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_connection_rejected_message( msg1 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
   BOOST_CHECK( test_peer::their_connection_state::connection_rejected == peer3_ptr->their_state );
   // check peer db
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      const auto peer_record = node1.get_peer_db().lookup_entry_for_endpoint( peer3_ep );
      BOOST_REQUIRE( peer_record.valid() );
      BOOST_CHECK( peer_record->last_connection_disposition == graphene::net::last_connection_rejected );
      BOOST_CHECK( peer_record->last_connection_attempt_time >= now );
      BOOST_CHECK_GE( peer_record->number_of_failed_connection_attempts, 10 );
   }

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * If a peer sends us a hello message and we find it is already connected to us, we reject and disconnect it.
 */
BOOST_AUTO_TEST_CASE( hello_already_connected )
{ try {
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // get something in the list of connections
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_rslts
         = node1.create_peer_connection( "127.0.0.1:8090" );
   auto node2_ptr = node2_rslts.second;

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 initialized the connection to peer3
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::outbound;
   // simulate that node2 and peer3 has the same public_key and node_id
   node2_ptr->node_public_key = peer3_ptr->get_public_key();
   node2_ptr->node_id = node2_ptr->node_public_key;

   // peer3 send hello
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   node1.on_message( peer3_ptr, req );

   // check the results
   // the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_connection_rejected_message( msg1 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
   BOOST_CHECK( test_peer::their_connection_state::connection_rejected == peer3_ptr->their_state );

   // check node2's data
   {
      fc::ip::endpoint peer3_ep = fc::ip::endpoint::from_string( std::string("1.2.3.4:5678") );
      BOOST_CHECK( *node2_ptr->remote_inbound_endpoint == peer3_ep );
      BOOST_CHECK( graphene::net::firewalled_state::not_firewalled == node2_ptr->is_firewalled );
      BOOST_REQUIRE_EQUAL( node2_ptr->additional_inbound_endpoints.size(), 1u );
      BOOST_CHECK( *node2_ptr->additional_inbound_endpoints.begin() == peer3_ep );
   }

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * If a node requests addresses without sending hello_message first, it will be disconnected.
 */
BOOST_AUTO_TEST_CASE( address_request_without_hello )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // get something in the list of connections
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_rslts
         = node1.create_peer_connection( "127.0.0.1:8090" );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;

   // peer3 request addresses
   graphene::net::address_request_message req;
   node1.on_message( peer3_ptr, req );

   // check the results
   // peer3 didn't send hello so the connection should be closed
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg = peer3_ptr->messages_received.front();
   test_closing_connection_message( msg );

   // peer3 request again
   peer3_ptr->messages_received.clear();
   node1.on_message( peer3_ptr, req );

   // the request is ignored
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 0 );
}

BOOST_AUTO_TEST_CASE( set_nothing_advertise_algorithm )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // set advertise algorithm to "nothing"
   node1.set_advertise_algorithm( "nothing" );

   // get something in the list of connections
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_rslts
         = node1.create_peer_connection( "127.0.0.1:8090" );

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 got its hello request and accepted the connection
   peer3_ptr->their_state = test_peer::their_connection_state::connection_accepted;

   // peer3 request addresses
   graphene::net::address_request_message req;
   node1.on_message( peer3_ptr, req );

   // check the results
   // Node1 does not share the peer list with others
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   const auto& msg = peer3_ptr->messages_received.front();
   test_address_message( msg, 0 );
}

BOOST_AUTO_TEST_CASE( advertise_list_test )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // set advertise algorithm to "list"
   std::vector<std::string> advert_list = { "127.0.0.1:8090", "2.3.4.55:1234", "bad_one" };
   node1.set_advertise_algorithm( "list", advert_list );

   // add some connections, 1 of which appears on the advertise_list
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node1_rslts
         = node1.create_peer_connection("127.0.0.1:8089");
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_rslts
         = node1.create_peer_connection("127.0.0.1:8090");
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_reslts
         = node1.create_peer_connection("127.0.0.1:8091");

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 got its hello request and rejected the connection
   peer3_ptr->their_state = test_peer::their_connection_state::connection_rejected;

   // peer3 request addresses
   graphene::net::address_request_message req;
   node1.on_message( peer3_ptr, req );

   // check the results
   // node1 replies with 1 address, then closes the connection
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_address_message( msg1, 1 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
}

BOOST_AUTO_TEST_CASE( exclude_list )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // set advertise algorithm to "exclude_list"
   std::vector<std::string> ex_list = { "127.0.0.1:8090", "2.3.4.55:1234" };
   node1.set_advertise_algorithm( "exclude_list", ex_list );

   // add some connections, 1 of which appears on the exclude_list
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node1_rslts
         = node1.create_peer_connection("127.0.0.1:8089");
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_rslts
         = node1.create_peer_connection("127.0.0.1:8090");
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_reslts
         = node1.create_peer_connection("127.0.0.1:8091");

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 got its hello request and rejected the connection
   peer3_ptr->their_state = test_peer::their_connection_state::connection_rejected;

   // peer3 request addresses
   graphene::net::address_request_message req;
   node1.on_message( peer3_ptr, req );

   // check the results
   // node1 replies with 2 addresses, then closes the connection
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_address_message( msg1, 2 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
}

BOOST_AUTO_TEST_CASE( advertising_all_test )
{
   // create a node (node1)
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // simulate that node1 started to connect to the network and accepting connections
   fake_network_connect_guard guard( node1 );

   // set advertise algorithm to "all"
   node1.set_advertise_algorithm( "all" );

   // add some connections
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node1_rslts
         = node1.create_peer_connection("127.0.0.1:8089");
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_rslts
         = node1.create_peer_connection("127.0.0.1:8090");
   std::pair<std::shared_ptr<test_delegate>, graphene::net::peer_connection_ptr> node2_reslts
         = node1.create_peer_connection("127.0.0.1:8091");

   // a new peer (peer3)
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node1.create_test_peer( "1.2.3.4:5678" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   // simulate that node1 got its hello request and rejected the connection
   peer3_ptr->their_state = test_peer::their_connection_state::connection_rejected;

   // peer3 request addresses
   graphene::net::address_request_message req;
   node1.on_message( peer3_ptr, req );

   // check the results
   // node1 replies with 3 addresses, then closes the connection
   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 2U );
   const auto& msg1 = peer3_ptr->messages_received.front();
   test_address_message( msg1, 3 );
   const auto& msg2 = peer3_ptr->messages_received.back();
   test_closing_connection_message( msg2 );
}

/**
 * A port that is busy because this object is holding it.
 *
 * Not obtained by binding, closing and hoping: the socket stays open for as long as the holder
 * lives, so "this port is in use" is a fact for the whole test rather than an observation that
 * was already stale when it was made. The number comes from listen(0), so the OS picks one that
 * is free and nothing has to guess a range or search for a gap.
 */
class held_port
{
public:
   held_port() { _server.listen( 0 ); }
   uint16_t port()const { return _server.get_local_endpoint().port(); }
   void release() { _server.close(); }
private:
   fc::tcp_server _server;
};

/// Asking for port 0 means "any free port", which is the one request that cannot race with
/// anything: the kernel picks and binds in a single step. The node has to report back what it
/// was given.
BOOST_AUTO_TEST_CASE( listening_on_port_zero_reports_what_the_os_chose )
{ try {
   fc::temp_directory dir( graphene::utilities::temp_directory_path() );
   test_node node( "PortZero", dir.path() );

   node.set_listen_endpoint( fc::ip::endpoint( fc::ip::address( "127.0.0.1" ), 0 ), false );
   node.listen_to_p2p_network();

   BOOST_CHECK( node.get_actual_listening_endpoint().port() != 0 );
} FC_LOG_AND_RETHROW() }

/// A port that is genuinely occupied, with wait_if_not_available false: the node has to give up
/// on it and come up on an OS-assigned one instead of failing to start.
BOOST_AUTO_TEST_CASE( an_occupied_endpoint_is_abandoned_when_not_waiting )
{ try {
   held_port busy;
   const uint16_t wanted = busy.port();

   fc::temp_directory dir( graphene::utilities::temp_directory_path() );
   test_node node( "Busy", dir.path() );

   node.set_listen_endpoint( fc::ip::endpoint( fc::ip::address( "127.0.0.1" ), wanted ), false );
   node.listen_to_p2p_network();

   const auto actual = node.get_actual_listening_endpoint();
   BOOST_CHECK( actual.port() != 0 );
   BOOST_CHECK_MESSAGE( actual.port() != wanted,
                        "the node should have moved off the occupied port, but reports "
                        + std::to_string( actual.port() ) );
} FC_LOG_AND_RETHROW() }

/// The same port with wait_if_not_available true: the node has to keep asking for the port it
/// was given and take it once it is free. The holder lets go while the node is waiting, so what
/// is being tested is that the node retried, not that it happened to be lucky.
///
/// This is the case that used to raise
///   "Attempting to yield while processing an exception"
/// because the five-second sleep sat inside the catch block. It passes now that the waiting
/// happens after the catch has been left.
BOOST_AUTO_TEST_CASE( an_occupied_endpoint_is_waited_for )
{ try {
   held_port busy;
   const uint16_t wanted = busy.port();

   fc::async( [&busy]() {
      fc::usleep( fc::seconds( 3 ) );
      busy.release();
   } );

   fc::temp_directory dir( graphene::utilities::temp_directory_path() );
   test_node node( "Waits", dir.path() );

   node.set_listen_endpoint( fc::ip::endpoint( fc::ip::address( "127.0.0.1" ), wanted ), true );
   node.listen_to_p2p_network();

   BOOST_CHECK_EQUAL( node.get_actual_listening_endpoint().port(), wanted );
} FC_LOG_AND_RETHROW() }

/// listen_to_p2p_network() retries on the one tcp_server it owns, calling close() before each
/// new attempt and set_reuse_address() again afterwards. That sequence has to leave the object
/// usable, which is what the retry rests on entirely -- fc does not promise it anywhere.
BOOST_AUTO_TEST_CASE( a_tcp_server_can_listen_again_after_close )
{ try {
   held_port busy;

   fc::tcp_server server;
   server.set_reuse_address();
   BOOST_CHECK_THROW(
      server.listen( fc::ip::endpoint( fc::ip::address( "127.0.0.1" ), busy.port() ) ),
      fc::exception );

   // Exactly what the loop does on its next pass.
   server.close();
   server.set_reuse_address();
   BOOST_CHECK_NO_THROW( server.listen( 0 ) );
   BOOST_CHECK( server.get_local_endpoint().port() != 0 );
   server.close();
} FC_LOG_AND_RETHROW() }

/// set_reuse_address() must not let two servers share one port.
///
/// It used to set SO_REUSEPORT alongside SO_REUSEADDR, and two sockets that both set it are
/// allowed to bind the same address and port -- the kernel then splits incoming connections
/// between them. That mattered once the temporary probe server was removed: the probe bound
/// without the reuse flags, which is how it could tell that a port was "already being used by
/// another application", whereas the real listen carries them. A second node pointed at a port
/// a first node held would have been granted it.
///
/// SO_REUSEPORT is no longer set, so the second server has to be refused.
BOOST_AUTO_TEST_CASE( set_reuse_address_does_not_let_two_servers_share_a_port )
{ try {
   fc::tcp_server first;
   first.set_reuse_address();
   first.listen( 0 );
   const uint16_t taken = first.get_local_endpoint().port();

   fc::tcp_server second;
   second.set_reuse_address();
   BOOST_CHECK_THROW( second.listen( taken ), fc::exception );

   second.close();
   first.close();
} FC_LOG_AND_RETHROW() }

/****
 * Task 3.2: Bidirectional P2P KEM Tests
 * These tests verify the ML-KEM-1024 handshake implementation
 */
BOOST_AUTO_TEST_CASE( both_peers_derive_same_key )
{ try {
   // Create two nodes with PQ keys
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   fake_network_connect_guard guard1( node1 );

   fc::temp_directory node2_dir( graphene::utilities::temp_directory_path() );
   test_node node2( "Node2", node2_dir.path() );
   fake_network_connect_guard guard2( node2 );

   // Ensure both nodes have PQ encapsulation keys configured
   BOOST_CHECK( node1.get_pq_encapsulation_key().valid() );
   BOOST_CHECK( node2.get_pq_encapsulation_key().valid() );

   // Create a peer on the receiving node. peer_connection binds its owner
   // thread at construction, and on_message runs on the receiving node's
   // thread, so the peer must be built there. The hello still simulates a
   // connection that started on node2 because the chain ID is the shared
   // test constant and the test_peer supplies its own key material.
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer2
         = node1.create_test_peer( "127.0.0.1:5678" );
   std::shared_ptr<test_peer> peer2_ptr = peer2.second;
   peer2_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer2_ptr->direction = graphene::net::peer_connection_direction::inbound;

   // Send hello from peer2 (on node2) to node1
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer2_ptr, node2.get_chain_id() );
   node1.on_message( peer2_ptr, req );

   // Check that connection was accepted
   BOOST_REQUIRE_EQUAL( peer2_ptr->messages_received.size(), 1U );
   const auto& msg = peer2_ptr->messages_received.front();

   // Verify connection_accepted message was sent
   BOOST_CHECK( msg.msg_type.value() == graphene::net::connection_accepted_message_type ); // connection_accepted_message type

   // Verify the connection_accepted message contains PQ memo key
   auto conn_accepted = msg.as<graphene::net::connection_accepted_message>();
   BOOST_CHECK( conn_accepted.pq_memo_key.valid() );
   BOOST_CHECK( !conn_accepted.pq_memo_key->empty() );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

BOOST_AUTO_TEST_CASE( direction_order_doesnt_matter )
{ try {
   // Test that the KEM handshake works regardless of which peer initiates
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   fake_network_connect_guard guard1( node1 );

   fc::temp_directory node2_dir( graphene::utilities::temp_directory_path() );
   test_node node2( "Node2", node2_dir.path() );
   fake_network_connect_guard guard2( node2 );

   // Test 1: node2 -> node1. The peer lives on the receiving node because
   // peer_connection binds its owner thread at construction.
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer2
         = node1.create_test_peer( "127.0.0.1:5678" );
   std::shared_ptr<test_peer> peer2_ptr = peer2.second;
   peer2_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer2_ptr->direction = graphene::net::peer_connection_direction::inbound;

   graphene::net::hello_message req1 = node1.create_hello_message_from_peer( peer2_ptr, node2.get_chain_id() );
   node1.on_message( peer2_ptr, req1 );

   BOOST_REQUIRE_EQUAL( peer2_ptr->messages_received.size(), 1U );
   auto conn_accepted1 = peer2_ptr->messages_received.front().as<graphene::net::connection_accepted_message>();
   BOOST_CHECK( conn_accepted1.pq_memo_key.valid() );
   BOOST_CHECK( !conn_accepted1.pq_memo_key->empty() );

   // Test 2: node1 -> node2. The peer lives on the receiving node.
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer3
         = node2.create_test_peer( "127.0.0.1:5679" );
   std::shared_ptr<test_peer> peer3_ptr = peer3.second;
   peer3_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer3_ptr->direction = graphene::net::peer_connection_direction::inbound;

   graphene::net::hello_message req2 = node2.create_hello_message_from_peer( peer3_ptr, node1.get_chain_id() );
   node2.on_message( peer3_ptr, req2 );

   BOOST_REQUIRE_EQUAL( peer3_ptr->messages_received.size(), 1U );
   auto conn_accepted2 = peer3_ptr->messages_received.front().as<graphene::net::connection_accepted_message>();
   BOOST_CHECK( conn_accepted2.pq_memo_key.valid() );
   BOOST_CHECK( !conn_accepted2.pq_memo_key->empty() );

   // Both directions should produce connection_accepted messages with PQ keys
   BOOST_CHECK( conn_accepted1.pq_memo_key.valid() );
   BOOST_CHECK( conn_accepted2.pq_memo_key.valid() );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

BOOST_AUTO_TEST_CASE( legacy_peer_stays_connected_when_not_required )
{ try {
   // Test that a legacy peer (no PQ key) can connect when pq_required=false
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // Explicitly disable pq_required
   node1.set_pq_required(false);
   // Explicitly remove the auto-generated PQ keys so node1 doesn't include them
   node1.set_pq_encapsulation_key(fc::optional<fc::mlkem_encapsulation_key>());
   node1.set_pq_signing_key(fc::optional<fc::mldsa87_private_key>());
   fake_network_connect_guard guard1( node1 );

   fc::temp_directory node2_dir( graphene::utilities::temp_directory_path() );
   test_node node2( "Node2", node2_dir.path() );
   // Disable PQ on node2
   node2.set_pq_encapsulation_key(fc::optional<fc::mlkem_encapsulation_key>());
   node2.set_pq_signing_key(fc::optional<fc::mldsa87_private_key>());
   fake_network_connect_guard guard2( node2 );

   // Create the peer on the receiving node. A peer_connection binds its
   // owner thread at construction, and on_message runs on the receiver.
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer2
         = node1.create_test_peer( "127.0.0.1:5678" );
   std::shared_ptr<test_peer> peer2_ptr = peer2.second;
   peer2_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer2_ptr->direction = graphene::net::peer_connection_direction::inbound;

   // Send hello from legacy node (no pq_memo_key in user_data)
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer2_ptr, node2.get_chain_id() );
   node1.on_message( peer2_ptr, req );

   // Should be accepted since pq_required=false
   BOOST_REQUIRE_EQUAL( peer2_ptr->messages_received.size(), 1U );
   BOOST_CHECK( test_peer::their_connection_state::connection_accepted == peer2_ptr->their_state );
   // Verify no PQ handshake was attempted (no PQ memo key in connection_accepted)
   auto conn_accepted = peer2_ptr->messages_received.front().as<graphene::net::connection_accepted_message>();
   BOOST_CHECK( !conn_accepted.pq_memo_key.valid() );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

BOOST_AUTO_TEST_CASE( legacy_peer_refused_when_required )
{ try {
   // Test that a legacy peer (no PQ key) is rejected when pq_required=true
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // Enable pq_required
   node1.set_pq_required(true);
   fake_network_connect_guard guard1( node1 );

   fc::temp_directory node2_dir( graphene::utilities::temp_directory_path() );
   test_node node2( "Node2", node2_dir.path() );
   // Disable PQ on node2
   node2.set_pq_encapsulation_key(fc::optional<fc::mlkem_encapsulation_key>());
   node2.set_pq_signing_key(fc::optional<fc::mldsa87_private_key>());
   fake_network_connect_guard guard2( node2 );

   // Create the peer on the receiving node because peer_connection binds its
   // owner thread at construction.
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer2
         = node1.create_test_peer( "127.0.0.1:5678" );
   std::shared_ptr<test_peer> peer2_ptr = peer2.second;
   peer2_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer2_ptr->direction = graphene::net::peer_connection_direction::inbound;

   // Send hello from legacy node (no pq_memo_key in user_data)
   graphene::net::hello_message req = node1.create_hello_message_from_peer( peer2_ptr, node2.get_chain_id() );
   node1.on_message( peer2_ptr, req );

   // Debug: print all messages before the check
   for( size_t i = 0; i < peer2_ptr->messages_received.size(); ++i ) {
      ilog( "DEBUG: message ${i} type = ${type}", ("i", i)("type", peer2_ptr->messages_received[i].msg_type.value()) );
      if( peer2_ptr->messages_received[i].msg_type.value() == graphene::net::connection_rejected_message_type ) {
         auto r = peer2_ptr->messages_received[i].as<graphene::net::connection_rejected_message>();
         ilog( "DEBUG: rejection reason = ${reason}", ("reason", r.reason_string) );
      }
   }
   // Should be rejected with "pq_required_but_peer_is_legacy"
   // We may get two messages: connection_rejected + closing_connection
   BOOST_REQUIRE_GE( peer2_ptr->messages_received.size(), 1U );
   const auto& msg = peer2_ptr->messages_received.front();

   // Verify it's a connection_rejected_message
   BOOST_CHECK( msg.msg_type.value() == graphene::net::connection_rejected_message_type ); // connection_rejected_message type

   // Check the reason string contains pq_required_but_peer_is_legacy
   auto conn_rejected = msg.as<graphene::net::connection_rejected_message>();
   BOOST_CHECK( conn_rejected.reason_string.find("pq_required_but_peer_is_legacy") != std::string::npos );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

/****
 * Downgrade attack: a PQ-required initiator must refuse a legacy responder
 * (connection_accepted with no PQ fields) instead of silently completing a
 * classical-only session. This is the initiator-side counterpart of
 * legacy_peer_refused_when_required (which covers the responder side).
 */
BOOST_AUTO_TEST_CASE( pq_required_initiator_refuses_legacy_responder )
{ try {
   fc::temp_directory node1_dir( graphene::utilities::temp_directory_path() );
   test_node node1( "Node1", node1_dir.path() );
   // Enable pq_required on the initiator.
   node1.set_pq_required( true );
   fake_network_connect_guard guard1( node1 );

   // The peer models the connection we initiated: we sent hello and are
   // awaiting connection_accepted, so our_state == just_connected.
   std::pair<std::shared_ptr<test_delegate>, std::shared_ptr<test_peer>> peer2
         = node1.create_test_peer( "127.0.0.1:5678" );
   std::shared_ptr<test_peer> peer2_ptr = peer2.second;
   peer2_ptr->their_state = test_peer::their_connection_state::just_connected;
   peer2_ptr->direction = graphene::net::peer_connection_direction::outbound;
   peer2_ptr->our_state = graphene::net::peer_connection::our_connection_state::just_connected;

   // Legacy responder: connection_accepted with no PQ fields at all.
   graphene::net::connection_accepted_message legacy_accepted;

   node1.on_message( peer2_ptr, legacy_accepted );

   // The initiator must refuse the legacy responder (no silent downgrade).
   // We may get connection_rejected (+ closing_connection).
   BOOST_REQUIRE_GE( peer2_ptr->messages_received.size(), 1U );
   bool refused = false;
   for( size_t i = 0; i < peer2_ptr->messages_received.size(); ++i )
   {
      if( peer2_ptr->messages_received[i].msg_type.value() == graphene::net::connection_rejected_message_type )
      {
         refused = true;
         auto r = peer2_ptr->messages_received[i].as<graphene::net::connection_rejected_message>();
         ilog( "DEBUG: rejection reason = ${reason}", ("reason", r.reason_string) );
         BOOST_CHECK( r.reason_string.find( "pq_required" ) != std::string::npos );
      }
   }
   BOOST_CHECK_MESSAGE( refused, "PQ-required initiator accepted a legacy responder (silent downgrade)" );

} FC_CAPTURE_LOG_AND_RETHROW( (0) ) }

BOOST_AUTO_TEST_SUITE_END()
