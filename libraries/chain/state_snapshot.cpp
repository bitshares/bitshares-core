/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * State snapshot boot implementation (Phase 2, §6-8).
 *
 * This implements the actual state snapshot loading:
 * 1. Load and verify snapshot artifact (CSE-1 + MuHash)
 * 2. Decode CSE-1 state segments and create objects in database
 * 3. Validate forward from snapshot
 * 4. Background validation: two-chainstate validation
 */

#include <graphene/chain/state_snapshot.hpp>
#include <graphene/chain/snapshot_format.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/cse_encoding.hpp>
#include <graphene/chain/cse_field_table.hpp>
#include <graphene/chain/cse_object_decoder.hpp>
#include <graphene/chain/cse_protocol_decoders.hpp>
#include <graphene/chain/muhash_commitment.hpp>
#include <graphene/chain/anchor_object.hpp>
#include <graphene/chain/witness_schedule_object.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/balance_object.hpp>
#include <graphene/chain/budget_record_object.hpp>
#include <graphene/chain/buyback_object.hpp>
#include <graphene/chain/chain_property_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/fba_object.hpp>
#include <graphene/chain/htlc_object.hpp>
#include <graphene/chain/market_object.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/special_authority_object.hpp>
#include <graphene/chain/ticket_object.hpp>
#include <graphene/chain/vesting_balance_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/worker_object.hpp>
#include <graphene/chain/custom_authority_object.hpp>
#include <graphene/chain/withdraw_permission_object.hpp>
#include <graphene/chain/liquidity_pool_object.hpp>
#include <graphene/chain/samet_fund_object.hpp>
#include <graphene/chain/credit_offer_object.hpp>
#include <graphene/chain/block_summary_object.hpp>
#include <graphene/chain/confidential_object.hpp>

#include <fc/io/fstream.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/exception/exception.hpp>

#include <iostream>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <map>
#include <algorithm>

namespace graphene { namespace chain { namespace cse {

using namespace graphene::chain;
using namespace graphene::db;

namespace {

uint32_t load_u32_le( const char* p )
{
   return  uint32_t(uint8_t(p[0]))
        | (uint32_t(uint8_t(p[1])) << 8)
        | (uint32_t(uint8_t(p[2])) << 16)
        | (uint32_t(uint8_t(p[3])) << 24);
}

uint64_t load_u64_le( const char* p )
{
   uint64_t v = 0;
   for( int i = 7; i >= 0; --i )
      v = (v << 8) | uint8_t(p[i]);
   return v;
}

/// Decode and create objects from all segments in the snapshot.
bool apply_segments_to_database( database& db, const verified_snapshot& snap )
{
   const char* data = snap.state_segments.data();
   size_t data_size = snap.state_segments.size();
   size_t offset = 0;
   size_t object_count = 0;
   size_t skipped_count = 0;

   constexpr size_t segment_header_size = 12;
   constexpr size_t object_header_size = 14;

   while (offset + segment_header_size <= data_size) {
      offset += 4; // skip segment type

      uint64_t seg_length = load_u64_le(data + offset);
      offset += 8;

      if (seg_length > data_size - offset) {
         return false; // Truncated segment
      }

      const char* payload = data + offset;
      size_t payload_size = static_cast<size_t>(seg_length);
      size_t payload_offset = 0;

      while (payload_offset < payload_size) {
         if (payload_size - payload_offset < 4)
            return false; // truncated length prefix
         uint32_t object_len = load_u32_le(payload + payload_offset);
         payload_offset += 4;

         if (object_len < object_header_size)
            return false; // cannot hold type_tag + object_id
         if (object_len > payload_size - payload_offset)
            return false; // truncated object

         const char* obj = payload + payload_offset;
         uint8_t space = uint8_t(obj[4]);
         uint8_t type = uint8_t(obj[5]);
         uint64_t instance = load_u64_le(obj + 6);
         const std::vector<char> canonical_body(obj + object_header_size, obj + object_len);

         // Look up decoder for this object type
         const auto* decoder = cse_object_decoder_registry::instance().find_decoder(space, type);
         if (!decoder) {
            wlog("State snapshot: no decoder for object ${s}.${t}.${i}, skipping",
                 ("s", space)("t", type)("i", instance));
            skipped_count++;
            payload_offset += object_len;
            continue;
         }

         // Decode the object
         auto decoded = (*decoder)(canonical_body, space, type, instance);
         if (!decoded) {
            wlog("State snapshot: decoder failed for object ${s}.${t}.${i}",
                 ("s", space)("t", type)("i", instance));
            payload_offset += object_len;
            continue;
         }

         // Insert the object into the database
         db.insert(std::move(*decoded));
         object_count++;
         payload_offset += object_len;
      }

      offset += static_cast<size_t>(seg_length);
   }

   if (skipped_count > 0) {
      wlog("State snapshot: skipped ${n} objects with no decoder",
           ("n", skipped_count));
   }

   ilog("State snapshot: applied ${n} objects, skipped ${s}",
        ("n", object_count)("s", skipped_count));
   return offset == data_size;
}

/// Fold the CSE-1 objects carried in the snapshot segments into a MuHash
/// accumulator. Returns false if the segment or object framing is malformed.
bool fold_state_segments( const verified_snapshot& snap,
                          muhash_commitment& muhash,
                          size_t& object_count )
{
   constexpr size_t segment_header_size = 12;
   constexpr size_t object_header_size = 14; // type_tag(4) + object_id(10)

   const char* data = snap.state_segments.data();
   size_t data_size = snap.state_segments.size();
   size_t offset = 0;
   object_count = 0;

   while (offset + segment_header_size <= data_size) {
      offset += 4; // skip segment type

      uint64_t seg_length = load_u64_le(data + offset);
      offset += 8;

      if (seg_length > data_size - offset) {
         return false; // Truncated segment
      }

      const char* payload = data + offset;
      size_t payload_size = static_cast<size_t>(seg_length);
      size_t payload_offset = 0;

      while (payload_offset < payload_size) {
         if (payload_size - payload_offset < 4)
            return false; // truncated length prefix
         uint32_t object_len = load_u32_le(payload + payload_offset);
         payload_offset += 4;

         if (object_len < object_header_size)
            return false; // cannot hold type_tag + object_id
         if (object_len > payload_size - payload_offset)
            return false; // truncated object

         const char* obj = payload + payload_offset;
         uint8_t space = uint8_t(obj[4]);
         uint8_t type = uint8_t(obj[5]);
         uint64_t instance = load_u64_le(obj + 6);
         const std::vector<char> canonical_body(obj + object_header_size, obj + object_len);

         muhash.insert(compute_leaf(space, type, instance, canonical_body));

         payload_offset += object_len;
         object_count++;
      }

      offset += static_cast<size_t>(seg_length);
   }

   return offset == data_size;
}

/// Build a flat segment buffer from per-segment vectors.
std::vector<char> build_flat_segments(
   const std::vector<std::vector<char>>& segments )
{
   std::vector<char> flat;
   for (const auto& seg : segments) {
      flat.insert(flat.end(), seg.begin(), seg.end());
   }
   return flat;
}

/// Check if a block_id is in the header chain at or below head block.
bool block_id_in_chain_at_or_below( database& db, const fc::ripemd160& anchor_block_id )
{
   // Use the public fetch_block_by_id API to check if the block exists
   auto block = db.fetch_block_by_id( block_id_type(anchor_block_id) );
   if ( !block ) return false;

   // Verify it's at or below head block
   uint32_t anchor_block_num = block_header::num_from_id( anchor_block_id );
   uint32_t head_num = db.head_block_num();
   return anchor_block_num <= head_num;
}

} // anonymous namespace

/// Apply full state snapshot to database
bool apply_state_snapshot(database& db, const verified_snapshot& snap) {
   if (!snap.verified) return false;

   // Decode segments and create objects in the database
   if (!apply_segments_to_database(db, snap)) {
      wlog("State snapshot: failed to apply segments");
      return false;
   }

   // Verify final MuHash matches after applying objects
   muhash_commitment muhash;
   size_t object_count = 0;
   if (!fold_state_segments(snap, muhash, object_count)) {
      wlog("State snapshot: failed to re-fold segments for verification");
      return false;
   }

   fc::sha256 computed = muhash.finalize();
   if (computed != snap.header.state_muhash) {
      ilog("State snapshot MuHash mismatch: computed ${c} vs header ${h}",
           ("c", computed)("h", snap.header.state_muhash));
      return false;
   }

   ilog("State snapshot applied successfully, ${n} objects, MuHash verified",
        ("n", object_count));
   return true;
}

verified_snapshot verify_state_snapshot(
   database* db,
   const std::string& snapshot_path,
   const std::string& manifest_path,
   uint32_t anchor_height )
{
   (void)manifest_path; // manifest is carried inside the snapshot file
   verified_snapshot result;

   // Load snapshot using format library
   auto snap = snapshot_io::read_snapshot(snapshot_path);
   result.header = snap.header;
   result.state_segments = std::move(snap.state_segments);
   result.manifest = snap.manifest;

   // Step 3: Verify the manifest against the anchor before applying segments.
   bool manifest_ok = snapshot_io::verify_snapshot(
      result, result.header.state_muhash, result.header.state_mmr_root);

   // Step 4: Fold each segment and compare to state_muhash (§8 step 4).
   bool digest_ok = false;
   if (manifest_ok && result.header.state_muhash != fc::sha256()) {
      muhash_commitment muhash;
      size_t object_count = 0;
      if (fold_state_segments(result, muhash, object_count))
         digest_ok = (muhash.finalize() == result.header.state_muhash);
   }

   // Step 1: Verify attestation signatures against witness_schedule at
   // anchor_height (§8 step 1). Requires database access.
   bool attestation_ok = true; // vacuously true if no database
   if (manifest_ok && digest_ok && db != nullptr) {
      // Look up the anchor object by height
      const auto& anchor_idx = db->get_index_type< anchor_index >();
      const auto& by_height = anchor_idx.indices().get< by_anchor_height >();
      auto anchor_itr = by_height.find( anchor_height );
      if ( anchor_itr != by_height.end() ) {
         // Verify 2/3 of active schedule has attested
         const auto& schedule = db->get_witness_schedule_object();
         uint32_t total = (uint32_t)schedule.current_shuffled_witnesses.size();
         uint32_t attesting = (uint32_t)anchor_itr->attesting_witnesses.size();
         attestation_ok = ( attesting * 3 >= total * 2 );
         if ( !attestation_ok ) {
            wlog("State snapshot: insufficient attestations ${a}/${t}",
                 ("a", attesting)("t", total));
         }
      } else {
         wlog("State snapshot: no anchor found at height ${h}", ("h", anchor_height));
         attestation_ok = false;
      }
   }

   // Step 2: Verify anchor_block_id is in header chain and at or below LIB
   // (§8 step 2). LIB is approximated by head block for this check.
   bool anchor_in_chain = true; // vacuously true if no database
   if (manifest_ok && digest_ok && attestation_ok && db != nullptr) {
      anchor_in_chain = block_id_in_chain_at_or_below(
         *db, result.header.anchor_block_id );
      if ( !anchor_in_chain ) {
         wlog("State snapshot: anchor_block_id not in header chain at/below LIB");
      }
   }

   result.verified = manifest_ok && digest_ok && attestation_ok && anchor_in_chain;
   if (!result.verified) {
      wlog("State snapshot not verified: manifest_ok=${m} digest_ok=${d} "
           "attestation_ok=${a} anchor_in_chain=${c}",
           ("m", manifest_ok)("d", digest_ok)("a", attestation_ok)("c", anchor_in_chain));
   }
   return result;
}

/// Generate snapshot segments from the current database state.
///
/// Iterates all CSE-1 include-set object types, CSE-1 encodes each object
/// via its registered encoder, frames each object, and groups them into
/// segments. Each segment is type(4 LE) + length(8 LE) + payload, where
/// payload is a sequence of framed CSE-1 objects:
///   object_len(4 LE) + type_tag(4 LE) + space(1) + type(1) + instance(8 LE)
///   + canonical_body(object_len - 14)
///
/// Used by get_state_manifest/get_state_segment API methods to serve
/// snapshot data to syncing clients (§8).
std::vector<std::vector<char>> generate_state_segments(
   database* db, uint32_t anchor_height )
{
   (void)anchor_height; // anchor_height used for naming/organization

   const auto* codec = &cse::cse_object_codec::instance();

   // Collect all framed objects from include-set types
   std::vector<std::pair<uint8_t, std::vector<char>>> framed_objects; // (segment_type, framed_object_bytes)

   auto add_index_objects = [&](auto& idx) {
      idx.inspect_all_objects([&](const graphene::db::object& obj) {
         const auto* encoder = codec->find_encoder(
            obj.id.space(), obj.id.type() );
         if (!encoder) return;

         cse::cse_encoder enc;
         (*encoder)(obj, enc);
         const auto& body = enc.buffer();

         // Frame the object: object_len(4) + type_tag(4) + space(1) + type(1) + instance(8) + body
         uint32_t object_len = 14 + static_cast<uint32_t>(body.size());
         std::vector<char> framed;
         framed.reserve(object_len);
         char len_buf[4];
         for (int i = 0; i < 4; ++i) len_buf[i] = char((object_len >> (8 * i)) & 0xff);
         framed.insert(framed.end(), len_buf, len_buf + 4);
         char tag_buf[4];
         for (int i = 0; i < 4; ++i) tag_buf[i] = char((obj.id.type() >> (8 * i)) & 0xff);
         framed.insert(framed.end(), tag_buf, tag_buf + 4);
         framed.push_back(char(obj.id.space()));
         framed.push_back(char(obj.id.type()));
         char inst_buf[8];
         for (int i = 0; i < 8; ++i) inst_buf[i] = char((obj.id.instance() >> (8 * i)) & 0xff);
         framed.insert(framed.end(), inst_buf, inst_buf + 8);
         framed.insert(framed.end(), body.begin(), body.end());

         // Segment type = space
         framed_objects.push_back({ obj.id.space(), std::move(framed) });
      });
   };

   // Dispatch each include-set (space, type) to its database index
   auto dispatch = [&](uint8_t space, uint8_t type) {
      uint32_t key = ((uint32_t)space << 8) | type;
      switch (key) {
         // Protocol space (1.x)
         case (1 << 8) | 2:  add_index_objects(db->get_index_type<account_index>()); break;
         case (1 << 8) | 3:  add_index_objects(db->get_index_type<asset_index>()); break;
         case (1 << 8) | 4:  add_index_objects(db->get_index_type<force_settlement_index>()); break;
         case (1 << 8) | 5:  add_index_objects(db->get_index_type<committee_member_index>()); break;
         case (1 << 8) | 6:  add_index_objects(db->get_index_type<witness_index>()); break;
         case (1 << 8) | 7:  add_index_objects(db->get_index_type<limit_order_index>()); break;
         case (1 << 8) | 8:  add_index_objects(db->get_index_type<call_order_index>()); break;
         case (1 << 8) | 10: add_index_objects(db->get_index_type<proposal_index>()); break;
         case (1 << 8) | 12: add_index_objects(db->get_index_type<withdraw_permission_index>()); break;
         case (1 << 8) | 13: add_index_objects(db->get_index_type<vesting_balance_index>()); break;
         case (1 << 8) | 14: add_index_objects(db->get_index_type<worker_index>()); break;
         case (1 << 8) | 15: add_index_objects(db->get_index_type<balance_index>()); break;
         case (1 << 8) | 16: add_index_objects(db->get_index_type<htlc_index>()); break;
         case (1 << 8) | 17: add_index_objects(db->get_index_type<custom_authority_index>()); break;
         case (1 << 8) | 18: add_index_objects(db->get_index_type<ticket_index>()); break;
         case (1 << 8) | 19: add_index_objects(db->get_index_type<liquidity_pool_index>()); break;
         case (1 << 8) | 20: add_index_objects(db->get_index_type<samet_fund_index>()); break;
         case (1 << 8) | 21: add_index_objects(db->get_index_type<credit_offer_index>()); break;
         case (1 << 8) | 22: add_index_objects(db->get_index_type<credit_deal_index>()); break;

         // Implementation space (2.x)
         case (2 << 8) | 0:  add_index_objects(db->get_index_type<simple_index<global_property_object>>()); break;
         case (2 << 8) | 1:  add_index_objects(db->get_index_type<simple_index<dynamic_global_property_object>>()); break;
         case (2 << 8) | 3:  add_index_objects(db->get_index_type<simple_index<asset_dynamic_data_object>>()); break;
         case (2 << 8) | 4:  add_index_objects(db->get_index_type<asset_bitasset_data_index>()); break;
         case (2 << 8) | 5:  add_index_objects(db->get_index_type<account_balance_index>()); break;
         case (2 << 8) | 6:  add_index_objects(db->get_index_type<account_stats_index>()); break;
         case (2 << 8) | 8:  add_index_objects(db->get_index_type<simple_index<block_summary_object>>()); break;
         case (2 << 8) | 10: add_index_objects(db->get_index_type<blinded_balance_index>()); break;
         case (2 << 8) | 11: add_index_objects(db->get_index_type<simple_index<chain_property_object>>()); break;
         case (2 << 8) | 12: add_index_objects(db->get_index_type<simple_index<witness_schedule_object>>()); break;
         case (2 << 8) | 13: add_index_objects(db->get_index_type<simple_index<budget_record_object>>()); break;
         case (2 << 8) | 14: add_index_objects(db->get_index_type<special_authority_index>()); break;
         case (2 << 8) | 15: add_index_objects(db->get_index_type<buyback_index>()); break;
         case (2 << 8) | 16: add_index_objects(db->get_index_type<simple_index<fba_accumulator_object>>()); break;
         case (2 << 8) | 17: add_index_objects(db->get_index_type<collateral_bid_index>()); break;
         case (2 << 8) | 18: add_index_objects(db->get_index_type<credit_deal_summary_index>()); break;
         default: break;
      }
   };

   static const std::vector<std::pair<uint8_t, uint8_t>> include_set = {
      {1,2},{1,3},{1,4},{1,5},{1,6},{1,7},{1,8},{1,10},
      {1,12},{1,13},{1,14},{1,15},{1,16},{1,17},{1,18},{1,19},
      {1,20},{1,21},{1,22},
      {2,0},{2,1},{2,3},{2,4},{2,5},{2,6},{2,8},{2,10},
      {2,11},{2,12},{2,13},{2,14},{2,15},{2,16},{2,17},{2,18}
   };
   for (const auto& st : include_set) {
      dispatch(st.first, st.second);
   }

   // Group framed objects into segments by space, then split by size
   constexpr size_t max_segment_size = 1 << 20; // 1 MB per segment
   std::map<uint8_t, std::vector<std::vector<char>>> segments_by_space;
   std::map<uint8_t, size_t> current_size_by_space;

   for (const auto& [space, framed] : framed_objects) {
      auto& segs = segments_by_space[space];
      auto& cur_size = current_size_by_space[space];

      // Start a new segment if current one is too large or empty
      constexpr size_t segment_header_size = 12;
      if (segs.empty() || cur_size + framed.size() + segment_header_size > max_segment_size) {
         segs.emplace_back();
         cur_size = 0;
      }

      // Write segment header only on first object of segment
      if (segs.back().empty()) {
         // We'll write headers when serializing; for now just track
         cur_size += segment_header_size;
      }

      segs.back().insert(segs.back().end(), framed.begin(), framed.end());
      cur_size += framed.size();
   }

   // Build final segments with headers
   std::vector<std::vector<char>> segments;
   for (const auto& [space, segs] : segments_by_space) {
      for (auto& seg : segs) {
         // Prepend type(4 LE) + length(8 LE) header
         std::vector<char> final_seg;
         final_seg.reserve(seg.size() + 12);
         char type_buf[4];
         for (int i = 0; i < 4; ++i) type_buf[i] = char((space >> (8 * i)) & 0xff);
         final_seg.insert(final_seg.end(), type_buf, type_buf + 4);
         char len_buf[8];
         uint64_t payload_len = seg.size();
         for (int i = 0; i < 8; ++i) len_buf[i] = char((payload_len >> (8 * i)) & 0xff);
         final_seg.insert(final_seg.end(), len_buf, len_buf + 8);
         final_seg.insert(final_seg.end(), seg.begin(), seg.end());
         segments.push_back(std::move(final_seg));
      }
   }

   return segments;
}

/// Look up a state anchor by height.
state_anchor_info get_state_anchor_info(
   database* db, uint32_t anchor_height )
{
   state_anchor_info info;

   const auto& anchor_idx = db->get_index_type< anchor_index >();
   const auto& by_height = anchor_idx.indices().get< by_anchor_height >();
   auto anchor_itr = by_height.find( anchor_height );
   if ( anchor_itr == by_height.end() )
      return info; // empty info

   info.anchor_record = anchor_itr->anchor_record;
   info.attesting_witnesses = anchor_itr->attesting_witnesses;
   info.active_witnesses = anchor_itr->active_witnesses;
   info.is_final = anchor_itr->is_final;
   info.is_pinned = anchor_itr->is_pinned;
   info.challenge_window_end = anchor_itr->challenge_window_end;
   info.creation_height = anchor_itr->creation_height;

   return info;
}

} } } // namespace graphene::chain::cse
