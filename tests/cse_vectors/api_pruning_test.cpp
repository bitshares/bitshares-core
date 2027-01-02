/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Public API node pruning test (Phase 3, §7; PUBLIC_PLAN.md Task P-9).
 *
 * Verifies:
 *  * pruning is opt-in: disabled by default, enabled explicitly
 *  * pin / reorg-margin / archive-tier-URL accessors round-trip
 *  * prune_database() refuses without a pinned anchor (fail-closed)
 *  * archive tier URL is empty by default
 *
 * This is a standalone test executable; run it directly.
 */

#include <graphene/chain/database.hpp>

#include <fc/exception/exception.hpp>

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
      check(db.oldest_retained_block_num() == 1, "oldest retained is 1 when pruning off");
   }

   // --- Pin / reorg margin / archive tier URL accessors ---
   {
      database db;
      db.enable_pruning();
      db.set_oldest_trusted_pin(1000);
      db.set_pruning_reorg_margin(100);
      db.set_archive_tier_url("http://archive.example.com");

      check(db.oldest_trusted_pin() == 1000, "pin round-trips");
      check(db.pruning_reorg_margin() == 100, "reorg margin round-trips");
      check(db.archive_tier_url() == "http://archive.example.com", "archive tier URL round-trips");
      check(db.oldest_retained_block_num() == 900, "oldest retained = pin - margin");
   }

   // --- Prune refuses without a pinned anchor ---
   {
      database db;
      db.enable_pruning();
      db.set_oldest_trusted_pin(100);
      // No anchor exists at height 100 in an empty DB
      bool threw = false;
      try { db.prune_database(); }
      catch (const fc::exception&) { threw = true; }
      check(threw, "prune_database refuses when no pinned anchor exists at the pin");
   }

   // --- Archive tier URL empty by default ---
   {
      database db;
      check(db.archive_tier_url().empty(), "archive tier URL empty by default");
   }

   if (failures == 0) {
      std::printf("\nAll API pruning tests passed.\n");
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   return 1;
}
