/*
 * Copyright (c) 2017 Peter Conrad, and contributors.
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
#include <graphene/snapshot/snapshot.hpp>

#include <graphene/chain/database.hpp>

#include <fc/io/fstream.hpp>
#include <fc/crypto/sha256.hpp>

#include <sstream>
#include <iomanip>

using namespace graphene::snapshot_plugin;
using std::string;
using std::vector;

namespace bpo = boost::program_options;

static const char* OPT_BLOCK_NUM  = "snapshot-at-block";
static const char* OPT_BLOCK_TIME = "snapshot-at-time";
static const char* OPT_DEST       = "snapshot-to";
static const char* OPT_PQ_SIGNING_KEY = "snapshot-pq-signing-key";
static const char* OPT_PQ_SIGNATURE_TO = "snapshot-pq-signature-to";

void snapshot_plugin::plugin_set_program_options(
   boost::program_options::options_description& command_line_options,
   boost::program_options::options_description& config_file_options)
{
   command_line_options.add_options()
         (OPT_BLOCK_NUM, bpo::value<uint32_t>(), "Block number after which to do a snapshot")
         (OPT_BLOCK_TIME, bpo::value<string>(), "Block time (ISO format) after which to do a snapshot")
         (OPT_DEST, bpo::value<string>(), "Pathname of JSON file where to store the snapshot")
         (OPT_PQ_SIGNING_KEY, bpo::value<string>(), "Hex-encoded 32-byte seed for ML-DSA-87 snapshot signing key")
         (OPT_PQ_SIGNATURE_TO, bpo::value<string>(), "Pathname of file where to store the PQ signature")
         ;
   config_file_options.add(command_line_options);
}

std::string snapshot_plugin::plugin_name()const
{
   return "snapshot";
}

std::string snapshot_plugin::plugin_description()const
{
   return "Create snapshots at a specified time or block number.";
}

void snapshot_plugin::plugin_initialize(const boost::program_options::variables_map& options)
{ try {
   ilog("snapshot plugin: plugin_initialize() begin");

   if( options.count(OPT_BLOCK_NUM) > 0 || options.count(OPT_BLOCK_TIME) > 0 )
   {
      FC_ASSERT( options.count(OPT_DEST) > 0,
                 "Must specify snapshot-to in addition to snapshot-at-block or snapshot-at-time!" );
      dest = options[OPT_DEST].as<std::string>();
      if( options.count(OPT_BLOCK_NUM) > 0 )
         snapshot_block = options[OPT_BLOCK_NUM].as<uint32_t>();
      if( options.count(OPT_BLOCK_TIME) > 0 )
         snapshot_time = fc::time_point_sec::from_iso_string( options[OPT_BLOCK_TIME].as<std::string>() );

      // BTS-PQ-1 (WP-C6 item 6): optional PQ signing of snapshots with ML-DSA-87.
      // The signing key is derived from a 32-byte hex-encoded seed (FIPS 204 deterministic keygen).
      if( options.count(OPT_PQ_SIGNING_KEY) > 0 )
      {
         std::string seed_hex = options[OPT_PQ_SIGNING_KEY].as<std::string>();
         FC_ASSERT( seed_hex.size() == 64, "PQ signing key seed must be 32 bytes (64 hex chars)" );
         std::array<unsigned char, 32> seed{};
         for( size_t i = 0; i < 32; ++i )
         {
            unsigned int byte = 0;
            std::istringstream iss( seed_hex.substr( i * 2, 2 ) );
            iss >> std::hex >> byte;
            seed[i] = static_cast<unsigned char>( byte );
         }
         pq_signing_key = fc::mldsa87_private_key::from_seed( seed );
         pq_sign = true;
         ilog("snapshot plugin: PQ signing enabled with ML-DSA-87 key" );

         if( options.count(OPT_PQ_SIGNATURE_TO) > 0 )
            pq_signature_dest = options[OPT_PQ_SIGNATURE_TO].as<std::string>();
         else
         {
            pq_signature_dest = dest;
            pq_signature_dest = fc::path( dest.preferred_string() + ".sig" );
         }
      }

      // connect with no group specified to process after the ones with a group specified
      database().applied_block.connect( [&]( const graphene::chain::signed_block& b ) {
         check_snapshot( b );
      });
   }
   else
      ilog("snapshot plugin is not enabled because neither snapshot-at-block nor snapshot-at-time is specified");

   ilog("snapshot plugin: plugin_initialize() end");
} FC_LOG_AND_RETHROW() }

static void create_snapshot( const graphene::chain::database& db, const fc::path& dest,
                              const graphene::chain::block_id_type& block_id,
                              const fc::sha256& state_anchor )
{
   ilog("snapshot plugin: creating snapshot");
   fc::ofstream out;
   try
   {
      out.open( dest );
   }
   catch ( fc::exception& e )
   {
      wlog( "Failed to open snapshot destination: ${ex}", ("ex",e) );
      return;
   }
   // Commit snapshot to block id + state_hash so the PQ signature binds to a
   // specific chain state. New nodes can verify the snapshot was produced at
   // this exact block and that the state hash matches.
   out << "BTS_PQ_SNAPSHOT_V1\n";
   out << "block_id: " << block_id.str() << "\n";
   out << "state_anchor: " << state_anchor.str() << "\n";
   out << "---\n";
   for( uint32_t space_id = 0; space_id < 256; space_id++ )
      for( uint32_t type_id = 0; type_id < 256; type_id++ )
      {
         try
         {
            db.get_index( (uint8_t)space_id, (uint8_t)type_id );
         }
         catch (fc::assert_exception& e)
         {
            continue;
         }
         auto& index = db.get_index( (uint8_t)space_id, (uint8_t)type_id );
         index.inspect_all_objects( [&out]( const graphene::db::object& o ) {
            out << fc::json::to_string( o.to_variant() ) << '\n';
         });
      }
   out.close();
   ilog("snapshot plugin: created snapshot");
}

void snapshot_plugin::check_snapshot( const graphene::chain::signed_block& b )
{ try {
    uint32_t current_block = b.block_num();
    if( (last_block < snapshot_block && snapshot_block <= current_block)
           || (last_time < snapshot_time && snapshot_time <= b.timestamp) )
    {
        create_snapshot( database(), dest, b.id(), b.state_anchor.value );
        if( pq_sign )
            create_snapshot_pq_sign( dest, b.id(), b.state_anchor.value );
    }
    last_block = current_block;
    last_time = b.timestamp;
} FC_LOG_AND_RETHROW() }

void snapshot_plugin::create_snapshot_pq_sign( const fc::path& snapshot_path,
                                                const graphene::chain::block_id_type& block_id,
                                                const fc::sha256& state_anchor )
{ try {
    // BTS-PQ-1 (WP-C6 item 6): Sign snapshot with ML-DSA-87 so new nodes can
    // verify the snapshot was produced by a trusted key. Replay protection:
    // the signature binds the snapshot content to the signing key; any
    // modification invalidates it. The signature commits to block_id +
    // state_anchor so the snapshot cannot be replayed at a different chain
    // state.

    // Read the snapshot file content
    std::ifstream in( snapshot_path.preferred_string(), std::ios::binary );
    FC_ASSERT( in.is_open(), "Cannot open snapshot file for signing: ${p}", ("p", snapshot_path.preferred_string()) );
    std::vector<char> content( (std::istreambuf_iterator<char>(in) ), std::istreambuf_iterator<char>() );
    in.close();

    // Build the signed payload: block_id || state_anchor || content
    std::vector<char> payload;
    payload.reserve( 32 + 32 + content.size() );
    payload.insert( payload.end(), block_id._hash[0].data(), block_id._hash[0].data() + 32 );
    payload.insert( payload.end(), state_anchor.data(), state_anchor.data() + 32 );
    payload.insert( payload.end(), content.begin(), content.end() );

    // Sign with ML-DSA-87 (hedged signing per FIPS 204)
    auto signature = pq_signing_key.sign( payload );

    // Write the signature to the signature file
    fc::ofstream out;
    out.open( pq_signature_dest );
    out << fc::json::to_string( signature );
    out.close();

    ilog( "snapshot plugin: wrote PQ signature to ${p}", ("p", pq_signature_dest.preferred_string()) );
} FC_CAPTURE_AND_RETHROW( (snapshot_path) ) }

bool snapshot_plugin::verify_snapshot( const fc::path& snapshot_path,
                                        const fc::path& signature_path,
                                        const graphene::chain::block_id_type& block_id,
                                        const fc::sha256& state_anchor,
                                        const fc::mldsa87_public_key& signing_key )const
{
   // Read snapshot content
   std::ifstream in( snapshot_path.preferred_string(), std::ios::binary );
   FC_ASSERT( in.is_open(), "Cannot open snapshot file: ${p}", ("p", snapshot_path.preferred_string()) );
   std::vector<char> content( (std::istreambuf_iterator<char>(in) ), std::istreambuf_iterator<char>() );
   in.close();

   // Read signature
   std::ifstream sig_in( signature_path.preferred_string(), std::ios::binary );
   FC_ASSERT( sig_in.is_open(), "Cannot open signature file: ${p}", ("p", signature_path.preferred_string()) );
   std::string sig_str( (std::istreambuf_iterator<char>(sig_in) ), std::istreambuf_iterator<char>() );
   sig_in.close();

   // Parse signature from JSON (stored as hex string)
   fc::variant sig_variant = fc::json::from_string( sig_str );
   std::string sig_hex = sig_variant.as_string();
   std::vector<char> signature( sig_hex.size() / 2 );
   fc::from_hex( sig_hex, signature.data(), signature.size() );

   // Rebuild the signed payload: block_id || state_anchor || content
   std::vector<char> payload;
   payload.reserve( 32 + 32 + content.size() );
   payload.insert( payload.end(), block_id._hash[0].data(), block_id._hash[0].data() + 32 );
   payload.insert( payload.end(), state_anchor.data(), state_anchor.data() + 32 );
   payload.insert( payload.end(), content.begin(), content.end() );

   // Verify with ML-DSA-87
   return fc::mldsa87_verify( signing_key, payload, signature );
}
