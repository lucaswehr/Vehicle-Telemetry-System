#include <unity.h>
#include "liveness.h"

void test_fresh_beat_is_not_stale() {
  TEST_ASSERT_FALSE(beatIsStale(1000, 1000, SD_TASK_STALE_MS));
  TEST_ASSERT_FALSE(beatIsStale(1000 + 5, 1000, SD_TASK_STALE_MS));
}
void test_stale_only_after_the_limit() {
  TEST_ASSERT_FALSE(beatIsStale(1000 + SD_TASK_STALE_MS, 1000, SD_TASK_STALE_MS));      // exactly at the limit: still ok
  TEST_ASSERT_TRUE(beatIsStale(1000 + SD_TASK_STALE_MS + 1, 1000, SD_TASK_STALE_MS));
}
void test_the_limit_is_longer_than_the_queue_and_any_measured_stall() {
  TEST_ASSERT_TRUE(SD_TASK_STALE_MS > 15000UL);        // the 8 KB queue holds about 15 s
  TEST_ASSERT_TRUE(SD_TASK_STALE_MS > 1100UL * 10);    // 10x the worst stall measured so far (1.1 s)
}
void test_beat_stored_just_after_now_was_read_is_not_stale() {
  TEST_ASSERT_FALSE(beatIsStale(5000, 5003, SD_TASK_STALE_MS));       // the SD task wrote 3 ms "after" the main loop read the clock
  TEST_ASSERT_FALSE(beatIsStale(0, 1, SD_TASK_STALE_MS));
}
void test_clock_wraparound() {
  uint32_t beat = 0xFFFFFFFFu - 1000u;                                 // 1 s before the clock wraps
  TEST_ASSERT_FALSE(beatIsStale(beat + 29000u, beat, SD_TASK_STALE_MS));     // 29 s later, past the wrap
  TEST_ASSERT_TRUE(beatIsStale(beat + 31000u, beat, SD_TASK_STALE_MS));
}
void test_a_task_that_never_beat_is_stale_once_the_limit_passes() {
  TEST_ASSERT_TRUE(beatIsStale(SD_TASK_STALE_MS + 1, 0, SD_TASK_STALE_MS));     // beat left at 0 since boot
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_fresh_beat_is_not_stale);
  RUN_TEST(test_stale_only_after_the_limit);
  RUN_TEST(test_the_limit_is_longer_than_the_queue_and_any_measured_stall);
  RUN_TEST(test_beat_stored_just_after_now_was_read_is_not_stale);
  RUN_TEST(test_clock_wraparound);
  RUN_TEST(test_a_task_that_never_beat_is_stale_once_the_limit_passes);
  return UNITY_END();
}
