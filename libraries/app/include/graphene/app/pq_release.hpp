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
#pragma once

#include <graphene/protocol/pq_checkpoints.hpp>

#include <string>

namespace graphene { namespace app {

   /// BSIP PQ-C section 6: release keys and signed release checkpoints
   struct pq_release_config
   {
      boost::container::flat_set<protocol::public_key_type> keys;
      uint32_t                                      threshold = protocol::pq_release_min_threshold;
      std::vector<protocol::pq_release_checkpoints> sets;
   };

   /// The release keys and checkpoints compiled in from libraries/app/pq_release
   pq_release_config embedded_pq_release_config();

   /// Reads { "threshold": N, "keys": [ commitment, ... ] } into @p cfg (keys are added)
   void parse_pq_release_keys( const std::string& json, pq_release_config& cfg );

   /// Reads one signed checkpoint set or a JSON array of them
   std::vector<protocol::pq_release_checkpoints> parse_pq_release_checkpoints( const std::string& json );

} } // graphene::app
