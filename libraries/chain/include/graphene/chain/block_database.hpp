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
#include <fstream>
#include <graphene/protocol/block.hpp>

#include <fc/filesystem.hpp>
#include <fc/io/pq_format.hpp>
#include <functional>

namespace graphene { namespace chain {
   struct index_entry;
   using namespace graphene::protocol;

   /// Metadata for a raw block entry in the block log. Returned without
   /// deserializing the block body.
   struct raw_block_info
   {
      uint64_t   block_pos = 0;   // byte offset in "blocks" file
      uint32_t   block_size = 0;  // byte length of packed signed_block
      block_id_type block_id;     // id from the index entry
   };

   class block_database 
   {
      public:
         void open( const fc::path& dbdir );

         // Resolve the wire format for a block height. The owning database sets
         // this so store and every unpack use the block's recorded format; a
         // missing provider means legacy (pre-activation databases and tests).
         void set_format_provider( std::function<fc::raw::pq_format(uint32_t)> provider );
         bool is_open()const;
         void flush();
         void close();

         void store( const block_id_type& id, const signed_block& b );
         void remove( const block_id_type& id );

         /// Logically prune every stored block with number below block_num.
         /// Entries are invalidated through the index (size zeroed); the data
         /// bytes remain until the log is compacted. Returns entries pruned.
         uint64_t prune_below( uint32_t block_num );

         bool                   contains( const block_id_type& id )const;
         block_id_type          fetch_block_id( uint32_t block_num )const;
         optional<signed_block> fetch_optional( const block_id_type& id )const;
         optional<signed_block> fetch_by_number( uint32_t block_num )const;
         /// Return the packed signed_block bytes with no deserialization.
         /// boost::none when the entry is absent or logically pruned
         /// (block_size == 0).
         optional<vector<char>> fetch_raw_block( uint32_t block_num )const;
         /// Return index metadata (block_pos, block_size, block_id) without
         /// reading or unpacking the block body.
         optional<raw_block_info> raw_block_pos_and_size( uint32_t block_num )const;

         optional<signed_block> last()const;
         optional<block_id_type> last_id()const;
         size_t                 blocks_current_position()const;
         size_t                 total_block_size()const;
      private:
         optional<index_entry> last_index_entry()const;
         fc::path _index_filename;
         mutable std::fstream _blocks;
         mutable std::fstream _block_num_to_pos;
         std::function<fc::raw::pq_format(uint32_t)> _format_provider;

         fc::raw::pq_format format_for( uint32_t block_num )const;
   };
} }
