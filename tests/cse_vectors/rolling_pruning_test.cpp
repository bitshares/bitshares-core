/*
 * Copyright (c) 2026 Prunable Witness Nodes project
 * MIT License
 *
 * Rolling pruned window tests (ROLLING_SPEC.md, ROLLING_PLAN.md Task R-5).
 */

#include <graphene/chain/database.hpp>
#include <graphene/chain/anchor_object.hpp>
#include <graphene/chain/pruning_policy.hpp>

#include <cstdio>

using namespace graphene::chain;

namespace {
int failures = 0;
void check(bool cond, const char* msg) {
   if (cond) { std::printf("PASS: %s\n", msg); fflush(stdout); }
   else { std::printf("FAIL: %s\n", msg); ++failures; fflush(stdout); }
}
}

int main() {
   // --- Rolling window defaults to 0 (disabled) ---
   {
      database db;
      check(db.rolling_window_days() == 0, "rolling window days defaults to 0");
      check(!db.pruning_enabled(), "pruning is disabled by default");
   }

   // --- Rolling window days accessor round-trips ---
   {
      database db;
      db.set_rolling_window_days(7);
      check(db.rolling_window_days() == 7, "rolling window days round-trips");
      db.set_rolling_window_days(0);
      check(db.rolling_window_days() == 0, "rolling window days resets to 0");
   }

   // --- get_highest_pinned_anchor_at_or_below: no anchors ---
   {
      database db;
      auto result = cse::get_highest_pinned_anchor_at_or_below(db, 1000);
      check(!result, "no pinned anchor at or below cutoff when no anchors exist");
   }

   // --- get_highest_pinned_anchor_at_or_below: pinned anchor at exact cutoff ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 1000;
         a.creation_height = 1000;
         a.is_pinned = true;
         a.challenge_window_end = 1000 + 2880;
      });
      auto result = cse::get_highest_pinned_anchor_at_or_below(db, 1000);
      check(result && *result == 1000, "finds pinned anchor at exact cutoff");
   }

   // --- get_highest_pinned_anchor_at_or_below: pinned anchor below cutoff ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 1000;
         a.creation_height = 1000;
         a.is_pinned = true;
         a.challenge_window_end = 1000 + 2880;
      });
      auto result = cse::get_highest_pinned_anchor_at_or_below(db, 1500);
      check(result && *result == 1000, "finds pinned anchor below cutoff");
   }

   // --- get_highest_pinned_anchor_at_or_below: unpinned anchor is skipped ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 1000;
         a.creation_height = 1000;
         a.is_pinned = false;
         a.challenge_window_end = 1000 + 2880;
      });
      auto result = cse::get_highest_pinned_anchor_at_or_below(db, 1000);
      check(!result, "unpinned anchor is not returned");
   }

   // --- get_highest_pinned_anchor_at_or_below: highest pinned below cutoff ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 1000;
         a.creation_height = 1000;
         a.is_pinned = true;
         a.challenge_window_end = 1000 + 2880;
      });
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 2000;
         a.creation_height = 2000;
         a.is_pinned = true;
         a.challenge_window_end = 2000 + 2880;
      });
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 3000;
         a.creation_height = 3000;
         a.is_pinned = false;
         a.challenge_window_end = 3000 + 2880;
      });

      auto result = cse::get_highest_pinned_anchor_at_or_below(db, 2500);
      check(result && *result == 2000, "finds highest pinned anchor below cutoff");

      result = cse::get_highest_pinned_anchor_at_or_below(db, 3000);
      check(result && *result == 2000, "skips unpinned anchor, finds next pinned below");
   }

   // --- compute_rolling_pin: no anchors returns 0 ---
   {
      database db;
      auto pin = cse::compute_rolling_pin( db, 10000, 7 );
      check(pin == 0, "compute_rolling_pin returns 0 when no anchors exist");
   }

   // --- compute_rolling_pin: walks back N anchors to pinned cutoff ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 9000;
         a.creation_height = 9000;
         a.is_pinned = true;
         a.challenge_window_end = 9000 + 2880;
      });
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 9500;
         a.creation_height = 9500;
         a.is_pinned = true;
         a.challenge_window_end = 9500 + 2880;
      });
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 10000;
         a.creation_height = 10000;
         a.is_pinned = true;
         a.challenge_window_end = 10000 + 2880;
      });

      auto pin = cse::compute_rolling_pin( db, 10000, 1 );
      check(pin == 9500, "compute_rolling_pin walks back N anchors to pinned cutoff");
   }

   // --- compute_rolling_pin: skips unpinned cutoff, finds pinned below ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 9000;
         a.creation_height = 9000;
         a.is_pinned = true;
         a.challenge_window_end = 9000 + 2880;
      });
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 9500;
         a.creation_height = 9500;
         a.is_pinned = false;
         a.challenge_window_end = 9500 + 2880;
      });
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 10000;
         a.creation_height = 10000;
         a.is_pinned = false;
         a.challenge_window_end = 10000 + 2880;
      });

      auto pin = cse::compute_rolling_pin( db, 10000, 1 );
      check(pin == 9000, "compute_rolling_pin skips unpinned cutoff, finds pinned below");
   }

   // --- compute_rolling_pin: not enough anchors in window returns 0 ---
   {
      database db;
      db.create< state_anchor_object >( [&]( state_anchor_object& a ) {
         a.anchor_record.anchor_height = 10000;
         a.creation_height = 10000;
         a.is_pinned = true;
         a.challenge_window_end = 10000 + 2880;
      });

      auto pin = cse::compute_rolling_pin( db, 10000, 5 );
      check(pin == 0, "compute_rolling_pin returns 0 when not enough anchors in window");
   }

   if (failures == 0) {
      std::printf("\nAll rolling pruning tests passed.\n");
      fflush(stdout);
      return 0;
   }
   std::printf("\n%d test(s) FAILED.\n", failures);
   fflush(stdout);
   return 1;
}
