#include <unity.h>
#include "tripend.h"

static const uint32_t MIN = 60000UL;

void test_moving_never_ends() {
  TripEnd t; tripEndStart(t, 0, false);
  for (uint32_t ms = 0; ms < 60 * MIN; ms += 1000)
    TEST_ASSERT_FALSE(tripEndUpdate(t, ms, true, false));
}
void test_red_light_key_on_does_not_end() {
  TripEnd t; tripEndStart(t, 0, false);
  TEST_ASSERT_FALSE(tripEndUpdate(t, 3 * MIN, false, false));      // still for 3 minutes, key on
  TEST_ASSERT_FALSE(tripEndUpdate(t, 14 * MIN, false, false));
}
void test_still_15_minutes_ends_even_if_key_state_unknown() {
  TripEnd t; tripEndStart(t, 0, false);
  TEST_ASSERT_FALSE(tripEndUpdate(t, 15 * MIN - 1, false, false));
  TEST_ASSERT_TRUE(tripEndUpdate(t, 15 * MIN, false, false));
}
void test_key_off_2_minutes_ends() {
  TripEnd t; tripEndStart(t, 0, false);
  TEST_ASSERT_FALSE(tripEndUpdate(t, 10 * 1000, false, true));      // key goes off at 10 s
  TEST_ASSERT_FALSE(tripEndUpdate(t, 10 * 1000 + 2 * MIN - 1, false, true));
  TEST_ASSERT_TRUE(tripEndUpdate(t, 10 * 1000 + 2 * MIN, false, true));
}
void test_key_off_counts_from_key_off_not_from_stop() {
  TripEnd t; tripEndStart(t, 0, false);
  TEST_ASSERT_FALSE(tripEndUpdate(t, 10 * MIN, false, false));      // sat still 10 minutes, key on
  TEST_ASSERT_FALSE(tripEndUpdate(t, 10 * MIN + 1000, false, true)); // key off just now: wait the 2 minutes
  TEST_ASSERT_TRUE(tripEndUpdate(t, 12 * MIN + 1000, false, true));
}
void test_key_back_on_cancels() {
  TripEnd t; tripEndStart(t, 0, false);
  tripEndUpdate(t, 1000, false, true);
  TEST_ASSERT_FALSE(tripEndUpdate(t, 1 * MIN, false, false));       // key back on
  TEST_ASSERT_FALSE(tripEndUpdate(t, 2 * MIN + 5000, false, false));
  tripEndUpdate(t, 2 * MIN + 6000, false, true);                    // off again: timer restarts
  TEST_ASSERT_FALSE(tripEndUpdate(t, 3 * MIN, false, true));
  TEST_ASSERT_TRUE(tripEndUpdate(t, 4 * MIN + 6000, false, true));
}
void test_adapter_dropout_while_driving_does_not_end() {
  TripEnd t; tripEndStart(t, 0, false);
  for (uint32_t ms = 0; ms < 10 * MIN; ms += 1000)
    TEST_ASSERT_FALSE(tripEndUpdate(t, ms, true, true));            // moving with "key off" (adapter lost)
}
void test_movement_resets_the_timers() {
  TripEnd t; tripEndStart(t, 0, false);
  TEST_ASSERT_FALSE(tripEndUpdate(t, 14 * MIN, false, false));
  TEST_ASSERT_FALSE(tripEndUpdate(t, 14 * MIN + 1000, true, false));
  TEST_ASSERT_FALSE(tripEndUpdate(t, 28 * MIN, false, false));      // 14 min since moving: not yet
  TEST_ASSERT_TRUE(tripEndUpdate(t, 29 * MIN + 1000, false, false));
}
void test_is_moving_rules() {
  TEST_ASSERT_TRUE(tripIsMoving(true, 30.0f, false));
  TEST_ASSERT_FALSE(tripIsMoving(true, 1.0f, false));
  TEST_ASSERT_FALSE(tripIsMoving(true, 2.0f, false));               // must be strictly above
  TEST_ASSERT_TRUE(tripIsMoving(false, 0.0f, false));               // no fix, key on: unknown, counts as moving
  TEST_ASSERT_FALSE(tripIsMoving(false, 0.0f, true));               // no fix, key off: parked
  TEST_ASSERT_FALSE(tripIsMoving(true, 0.0f, true));
}
void test_no_fix_while_driving_then_parked_in_garage() {
  TripEnd t; tripEndStart(t, 0, false);
  for (uint32_t ms = 0; ms < 5 * MIN; ms += 1000)                   // 5 minutes with no fix, key on
    TEST_ASSERT_FALSE(tripEndUpdate(t, ms, tripIsMoving(false, 0, false), false));
  uint32_t park = 5 * MIN;                                          // parked in a garage: no fix, key off
  TEST_ASSERT_FALSE(tripEndUpdate(t, park, tripIsMoving(false, 0, true), true));
  TEST_ASSERT_TRUE(tripEndUpdate(t, park + 2 * MIN, tripIsMoving(false, 0, true), true));
}
void test_millis_wraparound() {
  uint32_t start = 0xFFFFFFFFu - 30000u;                            // clock wraps 30 s into the trip
  TripEnd t; tripEndStart(t, start, false);
  tripEndUpdate(t, start + 1000u, false, true);
  TEST_ASSERT_FALSE(tripEndUpdate(t, start + 1000u + 2 * MIN - 1, false, true));
  TEST_ASSERT_TRUE(tripEndUpdate(t, start + 1000u + 2 * MIN, false, true));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_moving_never_ends);
  RUN_TEST(test_red_light_key_on_does_not_end);
  RUN_TEST(test_still_15_minutes_ends_even_if_key_state_unknown);
  RUN_TEST(test_key_off_2_minutes_ends);
  RUN_TEST(test_key_off_counts_from_key_off_not_from_stop);
  RUN_TEST(test_key_back_on_cancels);
  RUN_TEST(test_adapter_dropout_while_driving_does_not_end);
  RUN_TEST(test_movement_resets_the_timers);
  RUN_TEST(test_is_moving_rules);
  RUN_TEST(test_no_fix_while_driving_then_parked_in_garage);
  RUN_TEST(test_millis_wraparound);
  return UNITY_END();
}
