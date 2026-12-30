/*
 * Copyright (c) 2018 oxarbitrage, and contributors.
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
#include <cstddef>
#include <string>
#include <vector>

#include <fc/variant_object.hpp>

namespace graphene { namespace utilities {

   namespace detail { class es_client_impl; }

class es_client
{
public:
   es_client( const std::string& p_base_url, const std::string& p_auth );

   bool check_status() const;
   std::string get_version() const;
   void check_version_7_or_above( bool& result ) const noexcept;

   bool send_bulk( const std::vector<std::string>& bulk_lines ) const;
   bool del( const std::string& path ) const;
   std::string get( const std::string& path ) const;
   std::string query( const std::string& path, const std::string& query ) const;

   /// When doing bulk operations, call @ref send_bulk when the approximate size of pending data reaches this value.
   static constexpr size_t request_size_threshold = 4 * 1024 * 1024; // 4MB
private:
   std::string base_url;
   std::string auth;
   std::shared_ptr<detail::es_client_impl> my;
};

std::vector<std::string> createBulk(const fc::mutable_variant_object& bulk_header, std::string&& data);

struct es_data_adaptor
{
   enum class data_type
   {
      static_variant_type,
      map_type,
      array_type // can be simple arrays, object arrays, static_variant arrays, or even nested arrays
   };

   static fc::variant adapt( const fc::variant_object& op, uint16_t max_depth );

   static fc::variant adapt( const fc::variants& v, data_type type, uint16_t max_depth );

   static fc::variant adapt_map_item( const fc::variants& v, uint16_t max_depth );

   static fc::variant adapt_static_variant( const fc::variants& v, uint16_t max_depth );

   /// Update directly, no return
   static void in_situ_adapt( fc::variants& v, uint16_t max_depth );

   /// Extract data from @p v into @p mv
   static void extract_data_from_variant( const fc::variant& v,
                                          fc::mutable_variant_object& mv,
                                          const std::string& prefix,
                                          uint16_t max_depth );

};

} } // end namespace graphene::utilities
