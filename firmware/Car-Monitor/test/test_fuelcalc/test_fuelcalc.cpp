#include <unity.h>
#include <math.h>
#include "fuelcalc.h"

void setUp() {}
void tearDown() {}

void test_gallons_per_hour_from_airflow() {
  // 10 g/s of air: 10 x 3600 / 14.7 / 2834 = 0.864 gal/h
  TEST_ASSERT_FLOAT_WITHIN(0.002f, 0.864f, fuelGalPerHour(10.0f));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, fuelGalPerHour(0.0f));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, fuelGalPerHour(-3.0f));
}

void test_calibration_scales_the_fuel_rate() {
  TEST_ASSERT_FLOAT_WITHIN(0.002f, 0.864f * 1.1f, fuelGalPerHour(10.0f, 1.1f));
}

void test_instant_mpg_matches_hand_calculation() {
  float mpg = 0;
  // 60 mph at 20 g/s: 20 x 0.0864 = 1.728 gal/h, so 60 / 1.728 = 34.7 mpg
  TEST_ASSERT_TRUE(fuelInstantMpg(60.0f, 20.0f, mpg));
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 34.7f, mpg);
  // the shortcut formula agrees: 11.57 x mph / MAF
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 11.57f * 60.0f / 20.0f, mpg);
}

void test_instant_mpg_unavailable_when_stopped_or_no_airflow() {
  float mpg = 123;
  TEST_ASSERT_FALSE(fuelInstantMpg(0.0f, 3.0f, mpg));      // idling: a fuel rate, not mpg
  TEST_ASSERT_FALSE(fuelInstantMpg(2.9f, 3.0f, mpg));      // below the minimum speed
  TEST_ASSERT_FALSE(fuelInstantMpg(50.0f, 0.0f, mpg));     // no airflow
  TEST_ASSERT_FALSE(fuelInstantMpg(50.0f, 0.2f, mpg));     // below the airflow floor
  TEST_ASSERT_EQUAL_FLOAT(123.0f, mpg);                    // never written on failure
}

void test_instant_mpg_is_capped() {
  float mpg = 0;
  TEST_ASSERT_TRUE(fuelInstantMpg(70.0f, 0.5f, mpg));      // coasting: absurdly high
  TEST_ASSERT_EQUAL_FLOAT(FUEL_MPG_MAX, mpg);
}

void test_trip_average_integrates_fuel_and_distance_together() {
  FuelStats s;
  // 60 mph at 20 g/s for one hour, in one-second steps
  for (uint32_t t = 0; t <= 3600000; t += 1000) fuelUpdate(s, true, true, 20.0f, true, 60.0f, t);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 60.0f, (float)s.miles);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.728f, (float)s.gallons);
  float mpg = 0;
  TEST_ASSERT_TRUE(fuelAverageMpg(s, mpg));
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 34.7f, mpg);
}

void test_idling_costs_fuel_without_distance() {
  FuelStats s;
  for (uint32_t t = 0; t <= 600000; t += 1000) fuelUpdate(s, true, true, 3.0f, true, 0.0f, t);   // 10 min at 3 g/s
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.0f, (float)s.miles);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0864f * 3.0f / 6.0f, (float)s.gallons);   // 0.259 gal/h for 1/6 h
}

void test_nothing_counts_before_the_trip_starts() {
  FuelStats s;
  for (uint32_t t = 0; t <= 30000; t += 1000) fuelUpdate(s, false, true, 20.0f, true, 60.0f, t);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)s.gallons);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)s.miles);
}

void test_interval_needs_both_airflow_and_speed() {
  FuelStats s;
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 0);
  fuelUpdate(s, true, false, 20.0f, true, 60.0f, 1000);    // airflow stale: skipped entirely
  fuelUpdate(s, true, true, 20.0f, false, 60.0f, 2000);    // speed unknown: skipped entirely
  TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)s.gallons);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)s.miles);
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 3000);
  TEST_ASSERT_TRUE(s.gallons > 0 && s.miles > 0);
}

void test_gaps_over_two_seconds_are_skipped() {
  FuelStats s;
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 0);
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 2500);     // the screen task stalled: do not guess
  TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)s.gallons);
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 3500);
  TEST_ASSERT_TRUE(s.gallons > 0);
}

void test_average_needs_a_tenth_of_a_mile() {
  FuelStats s;
  float mpg = 55;
  for (uint32_t t = 0; t <= 5000; t += 1000) fuelUpdate(s, true, true, 20.0f, true, 60.0f, t);   // 5 s = 0.083 mi
  TEST_ASSERT_FALSE(fuelAverageMpg(s, mpg));
  TEST_ASSERT_EQUAL_FLOAT(55.0f, mpg);
  for (uint32_t t = 6000; t <= 10000; t += 1000) fuelUpdate(s, true, true, 20.0f, true, 60.0f, t);
  TEST_ASSERT_TRUE(fuelAverageMpg(s, mpg));
}

void test_millis_rollover_is_safe() {
  FuelStats s;
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 0xFFFFFF00u);
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 0x000000E8u);   // 488 ms later across the wrap
  TEST_ASSERT_TRUE(s.gallons > 0);
}

void test_reset_clears_everything() {
  FuelStats s;
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 0);
  fuelUpdate(s, true, true, 20.0f, true, 60.0f, 500);
  fuelReset(s);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, (float)s.gallons);
  TEST_ASSERT_FALSE(s.haveLast);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_gallons_per_hour_from_airflow);
  RUN_TEST(test_calibration_scales_the_fuel_rate);
  RUN_TEST(test_instant_mpg_matches_hand_calculation);
  RUN_TEST(test_instant_mpg_unavailable_when_stopped_or_no_airflow);
  RUN_TEST(test_instant_mpg_is_capped);
  RUN_TEST(test_trip_average_integrates_fuel_and_distance_together);
  RUN_TEST(test_idling_costs_fuel_without_distance);
  RUN_TEST(test_nothing_counts_before_the_trip_starts);
  RUN_TEST(test_interval_needs_both_airflow_and_speed);
  RUN_TEST(test_gaps_over_two_seconds_are_skipped);
  RUN_TEST(test_average_needs_a_tenth_of_a_mile);
  RUN_TEST(test_millis_rollover_is_safe);
  RUN_TEST(test_reset_clears_everything);
  return UNITY_END();
}
