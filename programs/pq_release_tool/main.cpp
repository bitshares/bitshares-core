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
// pq_release_tool: release keys and signed release checkpoints (BSIP PQ-C section 6).
// See libraries/app/pq_release/README.md.

#include <graphene/app/pq_release.hpp>
#include <graphene/protocol/pq_checkpoints.hpp>

#include <fc/crypto/pq.hpp>
#include <fc/io/fstream.hpp>
#include <fc/io/json.hpp>

#include <fstream>
#include <iostream>
#include <sstream>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace graphene::protocol;

namespace {

   int usage()
   {
      std::cerr <<
         "Usage:\n"
         "  pq_release_tool keygen <scheme> <seed file>\n"
         "      new release key; writes the secret seed (hex) and prints the key commitment\n"
         "  pq_release_tool commitment <scheme> <seed file>\n"
         "  pq_release_tool block-id <block json file>\n"
         "      v2 id (pq_block_id_v2) of a block as returned by get_block\n"
         "  pq_release_tool create <chain id> <release> <checkpoint list> <output file>\n"
         "      checkpoint list: one '<block number> <v2 id>' pair per line\n"
         "  pq_release_tool sign <checkpoint file> <scheme> <seed file>\n"
         "  pq_release_tool verify <checkpoint file> [<threshold> <release key> ...]\n"
         "      without keys: against the release keys compiled into this tool\n"
         "Schemes:";
      for( const auto s : fc::pq::supported_schemes() )
         std::cerr << ' ' << fc::pq::get_scheme_info( s ).name;
      std::cerr << '\n';
      return 2;
   }

   fc::pq::scheme scheme_by_name( const std::string& name )
   {
      for( const auto s : fc::pq::supported_schemes() )
         if( name == fc::pq::get_scheme_info( s ).name )
            return s;
      FC_THROW( "Unknown scheme ${n}", ("n", name) );
   }

   std::string read_file( const std::string& path )
   {
      std::string s;
      fc::read_file_contents( fc::path( path ), s );
      return s;
   }

   void write_file( const std::string& path, const std::string& content )
   {
      std::ofstream out( path, std::ios::out | std::ios::trunc );
      FC_ASSERT( out, "Cannot write ${p}", ("p", path) );
      out << content << '\n';
   }

   /// A new file that only the owner can read (secret seeds); fails if it exists
   void write_secret_file( const std::string& path, const std::string& content )
   {
#ifndef _WIN32
      const int fd = ::open( path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600 );
      FC_ASSERT( fd >= 0, "Cannot create ${p} (it must not exist yet)", ("p", path) );
      const std::string data = content + '\n';
      const bool ok = ::write( fd, data.data(), data.size() ) == ssize_t( data.size() );
      FC_ASSERT( ::close( fd ) == 0 && ok, "Cannot write ${p}", ("p", path) );
#else
      FC_ASSERT( !fc::exists( path ), "${p} exists already", ("p", path) );
      write_file( path, content );   // keep the file in a directory only you can read
#endif
   }

   fc::pq::private_key load_key( const std::string& scheme_name, const std::string& seed_file )
   {
      std::string hex = read_file( seed_file );
      hex.erase( hex.find_last_not_of( " \n\r\t" ) + 1 );
      return fc::pq::private_key::from_seed( scheme_by_name( scheme_name ), fc::sha256( hex ) );
   }

   pq_release_checkpoints load_set( const std::string& path )
   {
      const auto sets = graphene::app::parse_pq_release_checkpoints( read_file( path ) );
      FC_ASSERT( sets.size() == 1, "${p} must hold exactly one checkpoint set", ("p", path) );
      return sets.front();
   }

   int run( const std::vector<std::string>& a )
   {
      if( a.empty() )
         return usage();
      const std::string& cmd = a[0];
      if( ( cmd == "keygen" || cmd == "commitment" ) && a.size() == 3 )
      {
         if( cmd == "keygen" )
         {
            FC_ASSERT( !fc::exists( a[2] ), "${p} exists already", ("p", a[2]) );
            const auto key = fc::pq::private_key::generate( scheme_by_name( a[1] ) );
            write_secret_file( a[2], key.get_seed().str() );
         }
         std::cout << std::string( pq_commitment_key( load_key( a[1], a[2] ).get_public_key() ) ) << '\n';
         return 0;
      }
      if( cmd == "block-id" && a.size() == 2 )
      {
         const auto block = fc::json::from_string( read_file( a[1] ) ).as<signed_block>( 200 );
         std::cout << block.block_num() << ' ' << pq_block_id_v2( block ).str() << '\n';
         return 0;
      }
      if( cmd == "create" && a.size() == 5 )
      {
         pq_release_checkpoints set;
         set.chain_id = chain_id_type( a[1] );
         set.release = a[2];
         std::istringstream in( read_file( a[3] ) );
         uint32_t num;
         std::string id;
         while( in >> num >> id )
            FC_ASSERT( set.checkpoints.emplace( num, fc::sha256( id ) ).second, "Block ${n} twice", ("n", num) );
         FC_ASSERT( !set.checkpoints.empty(), "No checkpoints in ${p}", ("p", a[3]) );
         write_file( a[4], fc::json::to_pretty_string( set ) );
         return 0;
      }
      if( cmd == "sign" && a.size() == 4 )
      {
         auto set = load_set( a[1] );
         set.sign( { load_key( a[2], a[3] ) } );
         write_file( a[1], fc::json::to_pretty_string( set ) );
         return 0;
      }
      if( cmd == "verify" && ( a.size() == 2 || a.size() >= 4 ) )
      {
         const auto set = load_set( a[1] );
         graphene::app::pq_release_config cfg;
         if( a.size() == 2 )
            cfg = graphene::app::embedded_pq_release_config();
         else
         {
            cfg.threshold = static_cast<uint32_t>( std::stoul( a[2] ) );
            for( size_t i = 3; i < a.size(); ++i )
               cfg.keys.insert( public_key_type( a[i] ) );
         }
         set.verify( set.chain_id, cfg.keys, cfg.threshold );
         std::cout << "ok: release " << set.release << ", " << set.checkpoints.size() << " checkpoints, "
                   << set.signatures.size() << " signatures\n";
         return 0;
      }
      return usage();
   }
}

int main( int argc, char** argv )
{
   try
   {
      return run( std::vector<std::string>( argv + 1, argv + argc ) );
   }
   catch( const fc::exception& e )
   {
      std::cerr << e.to_string() << '\n';
   }
   catch( const std::exception& e )
   {
      std::cerr << e.what() << '\n';
   }
   return 1;
}
