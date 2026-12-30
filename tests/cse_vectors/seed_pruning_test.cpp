/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Seed node pruning tests (Phase 3, §7; SEED_PLAN.md Task S-8).
 *
 * Verifies:
 *  * pruning is opt-in: disabled by default, enabled explicitly
 *  * pin / reorg-margin accessors and oldest-retained derivation
 *  * pruning policy: never-prune and may-prune sets
 *  * object ID string parsing (reference closure input)
 *  * fail-closed: pruning without a pin, or below an unpinned anchor, refuses
 *  * block_database::prune_below removes only blocks below the boundary
 *  * state sync serving helpers answer safely on an empty database (S-7)
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/database.hpp>
#include <graphene/chain/block_database.hpp>
#include <graphene/chain/pruning_policy.hpp>
#include <graphene/chain/state_snapshot.hpp>

#include <fc/exception/exception.hpp>
#include <fc/filesystem.hpp>

#include <cstdio>
#include <string>
#include <vector>

using namespace graphene::chain;

namespace {

int failures = 0;

void check(bool cond, const char* msg) {
   if (cond) {
      std::printf("PASS: %s\n", msg);
   } else {
      std::printf("FAIL: %s\n", msg);
      ++failures;
   }
}

} // anonymous namespace

int main() {
   // --- Pruning is opt-in: off by default ---
   {
      database db;
      check(!db.pruning_enabled(), "pruning is disabled by default");
      db.enable_pruning();
      check(db.pruning_enabled(), "enable_pruning turns pruning on");
   }

   // --- Pin / reorg margin accessors and oldest-retained derivation ---
   {
      database db;
      check(db.oldest_trusted_pin() == 0, "pin starts unset");
      check(db.oldest_retained_block_num() == 1,
            "oldest retained is 1 when pruning is off");

      db.enable_pruning();
      check(db.oldest_retained_block_num() == 1,
            "oldest retained is 1 when pin is unset");

      db.set_oldest_trusted_pin(1000);
      db.set_pruning_reorg_margin(100);
      check(db.oldest_trusted_pin() == 1000, "pin round-trips");
      check(db.pruning_reorg_margin() == 100, "reorg margin round-trips");
      check(db.oldest_retained_block_num() == 900,
            "oldest retained = pin - margin");

      db.set_oldest_trusted_pin(50); // pin below margin clamps at 1
      check(db.oldest_retained_block_num() == 1,
            "oldest retained clamps at 1 when pin < margin");

      db.set_oldest_trusted_pin(1000);
      db.set_pruning_reorg_margin(0);
      check(db.oldest_retained_block_num() == 1000,
            "oldest retained = pin when margin is 0");
   }

   // --- Pruning policy: never-prune and may-prune sets ---
   {
      using namespace graphene::chain::cse;
      check(pruning_policy::never_prune(1, 2), "1.2 account is never pruned");
      check(pruning_policy::never_prune(2, 0), "2.0 global property is never pruned");
      check(pruning_policy::never_prune(2, 19), "2.19 anchor chain is never pruned");
      check(!pruning_policy::never_prune(1, 11), "1.11 op history is not never-prune");
      check(pruning_policy::may_prune(1, 11), "1.11 op history may be pruned");
      check(pruning_policy::may_prune(2, 9), "2.9 account history may be pruned");
      check(pruning_policy::may_prune(2, 7), "2.7 transaction history may be pruned");
      check(!pruning_policy::may_prune(2, 6), "2.6 account statistics is not prunable");
      check(!pruning_policy::can_prune_below(100, false),
            "cannot prune below an unpinned anchor (invariant 4)");
      check(pruning_policy::can_prune_below(100, true),
            "can prune below a pinned anchor");

      bool all_never = true;
      for (const auto& st : pruning_policy::get_never_prune_types())
         all_never = all_never && pruning_policy::never_prune(st.first, st.second);
      check(all_never, "every listed never-prune type reports never-prune");

      bool all_may = true;
      for (const auto& st : pruning_policy::get_may_prune_types())
         all_may = all_may && pruning_policy::may_prune(st.first, st.second);
      check(all_may, "every listed may-prune type reports may-prune");
   }

   // --- Object ID string parsing ---
   {
      using namespace graphene::chain::cse;
      graphene::db::object_id_type id;

      check(parse_object_id_string("1.2.5", id) && id.space() == 1 &&
            id.type() == 2 && id.instance() == 5,
            "parses 1.2.5");
      check(!parse_object_id_string("1.2", id), "rejects 1.2 (two parts)");
      check(!parse_object_id_string("1.2.3.4", id), "rejects 1.2.3.4 (four parts)");
      check(!parse_object_id_string("a.b.c", id), "rejects non-numeric parts");
      check(!parse_object_id_string("256.1.1", id), "rejects space overflow");
      check(!parse_object_id_string("1.256.1", id), "rejects type overflow");
      check(!parse_object_id_string("1.1.18446744073709551616", id),
            "rejects instance overflow");
      check(!parse_object_id_string("", id), "rejects empty string");
      check(!parse_object_id_string("1..3", id), "rejects empty middle part");
   }

   // --- Fail closed: pruning refuses without a trusted pin ---
   {
      database db;
      db.enable_pruning();
      bool threw = false;
      try { db.prune_database(); }
      catch (const fc::exception&) { threw = true; }
      check(threw, "prune_database refuses when the pin is unset");

      // Pin set but no anchor at that height: invariant 4 refuses.
      db.set_oldest_trusted_pin(100);
      threw = false;
      try { db.prune_database(); }
      catch (const fc::exception&) { threw = true; }
      check(threw, "prune_database refuses when no pinned anchor exists at the pin");
   }

   // --- History pruning on an empty database is a safe no-op ---
   {
      database db;
      check(db.prune_core_history_objects(100) == 0,
            "history pruning on an empty database removes nothing");
   }

   // --- block_database::prune_below removes only blocks below the boundary ---
   {
      fc::temp_directory tmp;
      block_database bdb;
      bdb.open(tmp.path() / "blockdb");

      graphene::protocol::signed_block b1;
      b1.timestamp = fc::time_point_sec(1000);
      const auto id1 = b1.id();
      bdb.store(id1, b1);

      graphene::protocol::signed_block b2;
      b2.previous = id1;
      b2.timestamp = fc::time_point_sec(2000);
      const auto id2 = b2.id();
      bdb.store(id2, b2);

      check(bdb.contains(id1) && bdb.contains(id2), "both blocks stored");

      const uint64_t pruned = bdb.prune_below(2);
      check(pruned == 1, "prune_below(2) removes exactly block 1");
      check(!bdb.contains(id1), "block 1 pruned");
      check(bdb.contains(id2), "block 2 retained");

      bdb.flush();
      bdb.close();
   }

   // --- State sync serving helpers answer safely on an empty database ---
   {
      using namespace graphene::chain::cse;
      database db;

      auto info = get_state_anchor_info(&db, 42);
      check(info.anchor_record.anchor_height == 0 && info.attesting_witnesses.empty(),
            "get_state_anchor returns empty info for a missing anchor");

      auto segments = generate_state_segments(&db, 0);
      check(segments.empty(), "generate_state_segments returns no segments for empty state");
   }

   if (failures == 0) {
      std::printf("\nAll seed pruning tests passed.\n");
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   return 1;
}
