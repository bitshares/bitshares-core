/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Pruning policy implementation (Phase 3, §7).
 *
 * Never prune:
 *   - CSE include-set objects (protocol 1.2-1.22, impl 2.0, 2.1, 2.3-2.6, 2.8, 2.10-2.18)
 *   - Allocation counters
 *   - block_summary inside TaPoS window
 *   - block_log and undo from oldest trusted pin to head + reorg margin
 *   - anchor chain itself
 *
 * May prune:
 *   - block_log and undo strictly below oldest trusted pin
 *   - 1.11.x (operation_history), 2.7.x (transaction_history), 2.9.x (account_history)
 *   - market and fill history below horizon
 *
 * Four invariants:
 * 1. Never renumber IDs
 * 2. Never null history pointers (most_recent_op, total_ops, removed_ops stay byte-identical)
 * 3. Never prune reachable object (reference closure)
 * 4. Never prune below unpinned anchor
 */

#include <graphene/chain/pruning_policy.hpp>
#include <graphene/chain/database.hpp>
#include <graphene/chain/anchor_object.hpp>

#include <fc/exception/exception.hpp>
#include <fc/variant.hpp>

#include <limits>
#include <set>
#include <map>
#include <vector>

namespace graphene { namespace chain { namespace cse {

namespace {

/// Object spaces that can hold objects in this chain:
/// 1 protocol, 2 implementation, 5 market_history, 7 custom_operations.
const uint8_t known_spaces[] = { 1, 2, 5, 7 };

/// Fields that are opaque references after pruning (§7 invariant 2):
/// they may point at pruned objects and must stay byte-identical.
bool is_opaque_reference_field( const std::string& field_name )
{
   return field_name == "most_recent_op";
}

/// Recursively collect object IDs from a variant tree. Object IDs appear
/// as "space.type.instance" strings. Conservative: extra matches only keep
/// objects, they never allow a prune.
void collect_ids_from_variant( const fc::variant& v,
                               std::set<graphene::db::object_id_type>& out )
{
   switch( v.get_type() )
   {
      case fc::variant::object_type:
      {
         const fc::variant_object& obj = v.get_object();
         for( const auto& kv : obj )
         {
            if( is_opaque_reference_field( kv.key() ) )
               continue; // may dangle after pruning
            collect_ids_from_variant( kv.value(), out );
         }
         break;
      }
      case fc::variant::array_type:
         for( const auto& e : v.get_array() )
            collect_ids_from_variant( e, out );
         break;
      case fc::variant::string_type:
      {
         graphene::db::object_id_type id;
         if( parse_object_id_string( v.as_string(), id ) )
            out.insert( id );
         break;
      }
      default:
         break;
   }
}

} // anonymous namespace

bool pruning_policy::is_never_prune_type(uint8_t space, uint8_t type) {
   // CSE include-set types (§2.1) that must NEVER be pruned

   // Protocol space (1.x.x)
   if (space == 1) {
      switch (type) {
         case 2:  // account
         case 3:  // asset
         case 4:  // force_settlement
         case 5:  // committee_member
         case 6:  // witness
         case 7:  // limit_order
         case 8:  // call_order
         case 10: // proposal
         case 12: // withdraw_permission
         case 13: // vesting_balance
         case 14: // worker
         case 15: // balance
         case 16: // htlc
         case 17: // custom_authority
         case 18: // ticket
         case 19: // liquidity_pool
         case 20: // samet_fund
         case 21: // credit_offer
         case 22: // credit_deal
            return true;
         default:
            break;
      }
   }

   // Implementation space (2.x.x)
   if (space == 2) {
      switch (type) {
         case 0:  // global_property
         case 1:  // dynamic_global_property
         case 3:  // asset_dynamic_data
         case 4:  // asset_bitasset_data
         case 5:  // account_balance
         case 6:  // account_statistics
         case 8:  // block_summary (never prune inside TaPoS window)
         case 10: // blinded_balance
         case 11: // chain_property
         case 12: // witness_schedule
         case 13: // budget_record
         case 14: // special_authority
         case 15: // buyback
         case 16: // fba_accumulator
         case 17: // collateral_bid
         case 18: // credit_deal_summary
         case 19: // anchor (anchor chain)
            return true;
         default:
            break;
      }
   }

   return false;
}

bool pruning_policy::never_prune(uint8_t space, uint8_t type) {
   return is_never_prune_type(space, type);
}

bool pruning_policy::may_prune(uint8_t space, uint8_t type) {
   // May prune (§7):
   //   block_log and undo strictly below the oldest trusted pin
   //   1.11.x (operation_history), 2.7.x (transaction_history), 2.9.x (account_history)
   //   below the retention horizon
   //   market and fill history below horizon
   if (space == 1 && type == 11) return true;  // operation_history
   if (space == 2 && type == 7) return true;   // transaction_history
   if (space == 2 && type == 9) return true;   // account_history
   return false;
}

bool pruning_policy::can_prune_below(uint32_t anchor_height, bool anchor_is_pinned) {
   // Invariant 4: never prune below an unpinned anchor
   if (!anchor_is_pinned) return false;
   return true;
}

std::vector<std::pair<uint8_t, uint8_t>> pruning_policy::get_never_prune_types() {
   std::vector<std::pair<uint8_t, uint8_t>> types;

   // Protocol space
   const uint8_t proto_never[] = {2,3,4,5,6,7,8,10,12,13,14,15,16,17,18,19,20,21,22};
   for (uint8_t t : proto_never) types.push_back({1, t});

   // Implementation space
   const uint8_t impl_never[] = {0,1,3,4,5,6,8,10,11,12,13,14,15,16,17,18,19};
   for (uint8_t t : impl_never) types.push_back({2, t});

   return types;
}

std::vector<std::pair<uint8_t, uint8_t>> pruning_policy::get_may_prune_types() {
   return {{1, 11}, {2, 7}, {2, 9}}; // operation_history, transaction_history, account_history
}

/// Parse "space.type.instance" as printed by object_id variants.
bool parse_object_id_string( const std::string& s, graphene::db::object_id_type& out )
{
   const size_t d1 = s.find('.');
   if( d1 == std::string::npos ) return false;
   const size_t d2 = s.find('.', d1 + 1);
   if( d2 == std::string::npos ) return false;
   if( s.find('.', d2 + 1) != std::string::npos ) return false;
   if( d1 == 0 || d2 == d1 + 1 || d2 + 1 == s.size() ) return false;

   const std::string parts[3] = { s.substr(0, d1),
                                  s.substr(d1 + 1, d2 - d1 - 1),
                                  s.substr(d2 + 1) };
   uint64_t vals[3] = {0, 0, 0};
   for( int i = 0; i < 3; ++i )
      for( const char c : parts[i] )
      {
         if( c < '0' || c > '9' ) return false;
         if( vals[i] > (std::numeric_limits<uint64_t>::max() - 9) / 10 ) return false;
         vals[i] = vals[i] * 10 + uint64_t(c - '0');
      }

   if( vals[0] > 255 || vals[1] > 255 ) return false;
   if( vals[2] > 0x0000ffffffffffffULL ) return false; // 48-bit instance
   out = graphene::db::object_id_type( uint8_t(vals[0]), uint8_t(vals[1]), vals[2] );
   return true;
}

/// Reference closure: compute all objects reachable from roots.
/// Static form without a database cannot traverse; returns the roots.
std::set<graphene::db::object_id_type> compute_reference_closure(
   const std::set<graphene::db::object_id_type>& roots )
{
   // The live-database form is compute_database_reference_closure below.
   // Without a database there are no reference edges to follow.
   return roots;
}

/// Reference closure over the live database: every object ID referenced
/// by a retained (never-prune) object. Prunable objects are not sources:
/// references from them must not protect anything, otherwise the prunable
/// set would protect itself forever.
std::set<graphene::db::object_id_type> compute_database_reference_closure(
   database& db )
{
   std::set<graphene::db::object_id_type> closure;

   for( const uint8_t space : known_spaces )
      for( uint16_t type = 0; type < 256; ++type )
      {
         if( pruning_policy::may_prune( space, uint8_t(type) ) )
            continue; // prunable source: its references do not protect

         const db::index* idx = nullptr;
         try
         {
            idx = &db.get_index( space, uint8_t(type) );
         }
         catch( const fc::assert_exception& )
         {
            continue; // index does not exist
         }

         idx->inspect_all_objects( [&]( const db::object& o ) {
            collect_ids_from_variant( o.to_variant(), closure );
         });
      }

   return closure;
}

/// Check if pruning would violate any invariant.
/// Returns empty string if safe, error message if violated.
std::string check_pruning_invariants(database& db, uint32_t oldest_trusted_pin)
{
   if( oldest_trusted_pin == 0 )
      return "oldest trusted pin is unset (invariant 4)";

   // Invariant 4: never prune below an unpinned anchor.
   // The pin must name an anchor that is pinned, or final with its
   // challenge window elapsed (§5.2: provisional for C blocks, then pinned
   // if no valid dispute voided it).
   const auto& anchor_idx = db.get_index_type< anchor_index >();
   bool pin_is_trusted = false;
   for( const auto& a : anchor_idx.indices() )
   {
      if( a.creation_height != oldest_trusted_pin )
         continue;
      const bool window_elapsed = db.head_block_num() > a.challenge_window_end;
      pin_is_trusted = a.is_pinned || ( a.is_final && window_elapsed );
      break;
   }
   if( !pin_is_trusted )
      return "no pinned anchor at the oldest trusted pin height (invariant 4)";

   // Invariant 1: IDs are immutable (space, type, instance) tuples.
   // Structural: object_id_type has no renumber path. Nothing to check.

   // Invariant 2: history pointers in retained objects are never nulled.
   // They become opaque references after pruning and stay byte-identical.
   // Structural: pruning only removes 1.11/2.9/2.7 objects, never modifies
   // retained objects. The closure below skips these opaque fields.

   // Invariant 3: never prune an object reachable from a retained object.
   const auto closure = compute_database_reference_closure( db );
   for( const uint8_t space : {uint8_t(1), uint8_t(2)} )
      for( uint16_t type = 0; type < 256; ++type )
      {
         if( !pruning_policy::may_prune( space, uint8_t(type) ) )
            continue;

         const db::index* idx = nullptr;
         try
         {
            idx = &db.get_index( space, uint8_t(type) );
         }
         catch( const fc::assert_exception& )
         {
            continue;
         }

         bool referenced = false;
         idx->inspect_all_objects( [&]( const db::object& o ) {
            if( closure.count( o.id ) )
               referenced = true;
         });
         if( referenced )
            return "prunable object referenced by retained state (invariant 3)";
      }

   return "";
}

/// Rolling window support (§4 of ROLLING_SPEC.md)

/// Find the highest pinned anchor at or below cutoff_height.
/// Uses the by_anchor_height index (ordered_unique on creation_height).
/// Returns the anchor's creation_height, or none if no pinned anchor
/// exists at or below cutoff_height.
boost::optional<uint32_t> get_highest_pinned_anchor_at_or_below(
   database& db, uint32_t cutoff_height )
{
   const auto& anchor_idx = db.get_index_type< anchor_index >();
   const auto& by_height = anchor_idx.indices().get< by_anchor_height >();

   auto itr = by_height.upper_bound( cutoff_height );
   if( itr == by_height.begin() )
      return boost::none; // no anchor at or below cutoff

   --itr; // highest anchor at or below cutoff

   // Walk backward until we find a pinned anchor
   while( true )
   {
      if( itr->is_pinned )
         return itr->creation_height;
      if( itr == by_height.begin() )
         return boost::none;
      --itr;
   }
}

/// Compute the effective pruning pin for a rolling window of window_days.
/// Walks back window_days anchors via by_anchor_height (zero full-block
/// loads), then finds the highest pinned anchor at or below that cutoff.
/// Returns 0 if no pinned anchor exists within the window (no pruning
/// this cycle).
uint32_t compute_rolling_pin( database& db, uint32_t head_block_num, uint32_t window_days )
{
   const auto& anchor_idx = db.get_index_type< anchor_index >();
   const auto& by_height = anchor_idx.indices().get< by_anchor_height >();

   // Find the highest anchor at or below head_block_num()
   auto itr = by_height.upper_bound( head_block_num );
   if( itr == by_height.begin() )
      return 0; // no anchors exist yet

   --itr; // latest anchor at or below head

   // Walk back window_days anchors to find the cutoff anchor
   for( uint32_t i = 0; i < window_days; ++i )
   {
      if( itr == by_height.begin() )
         return 0; // not enough anchors in the window
      --itr;
   }

   uint32_t cutoff_height = itr->creation_height;

   auto pinned = get_highest_pinned_anchor_at_or_below( db, cutoff_height );
   if( !pinned )
      return 0; // no pinned anchor in the window

   return *pinned;
}

/// Verify pruning did not corrupt state.
bool verify_post_prune_integrity(database& db)
{
   // 1. Core singletons are still present.
   try
   {
      db.get_global_properties();
      db.get_dynamic_global_properties();
      db.get_chain_id();
      db.get_witness_schedule_object();
      db.get_core_asset();
   }
   catch( const fc::exception& )
   {
      return false;
   }

   // 2. The anchor chain is still intact.
   const auto& anchor_idx = db.get_index_type< anchor_index >();
   for( const auto& a : anchor_idx.indices() )
      if( a.anchor_record.anchor_height == 0 )
         return false;

   // 3. No remaining prunable object is referenced by retained state
   //    (invariant 3 holds after the prune).
   const auto closure = compute_database_reference_closure( db );
   for( const uint8_t space : {uint8_t(1), uint8_t(2)} )
      for( uint16_t type = 0; type < 256; ++type )
      {
         if( !pruning_policy::may_prune( space, uint8_t(type) ) )
            continue;
         const db::index* idx = nullptr;
         try
         {
            idx = &db.get_index( space, uint8_t(type) );
         }
         catch( const fc::assert_exception& )
         {
            continue;
         }
         bool referenced = false;
         idx->inspect_all_objects( [&]( const db::object& o ) {
            if( closure.count( o.id ) )
               referenced = true;
         });
         if( referenced )
            return false;
      }

   return true;
}

}}} // namespace graphene::chain::cse
