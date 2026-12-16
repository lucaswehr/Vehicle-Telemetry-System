#include <unity.h>
#include "dtc_watch.h"

void setUp() {}
void tearDown() {}

static DtcList codes(uint8_t n, uint16_t a = 0, uint16_t b = 0, uint16_t c = 0) {
  DtcList l;
  l.count = n;
  l.code[0] = a; l.code[1] = b; l.code[2] = c;
  return l;
}

static void expectAsk(DtcWatch& w, uint32_t now, DtcAsk want) {
  TEST_ASSERT_TRUE(dtcWatchNext(w, now) == want);
}

// The usual start: the light answers, then stored and pending answer. Leaves nothing due at `now`.
static void settle(DtcWatch& w, uint32_t now, bool on, uint8_t carCount, const DtcList& st, const DtcList& pe) {
  DtcReport r;
  dtcWatchStart(w, now);
  expectAsk(w, now, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, on, carCount, now);
  expectAsk(w, now, DtcAsk::STORED);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, st, now, r));
  expectAsk(w, now, DtcAsk::PENDING);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, pe, now, r));
  expectAsk(w, now, DtcAsk::NOTHING);
}

void test_start_asks_the_light_first() {
  DtcWatch w;
  dtcWatchStart(w, 1000);
  expectAsk(w, 1000, DtcAsk::LIGHT);
}

void test_start_reports_both_kinds_with_the_light_state() {
  DtcWatch w;
  DtcReport r;
  dtcWatchStart(w, 1000);
  expectAsk(w, 1000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, true, 2, 1000);
  expectAsk(w, 1000, DtcAsk::STORED);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(2, 0x0133, 0x0420), 1010, r));
  TEST_ASSERT_EQUAL_UINT8(DTC_MODE_STORED, r.mode);
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_ON, r.light);
  TEST_ASSERT_EQUAL_UINT8(2, r.list.count);
  TEST_ASSERT_EQUAL_HEX16(0x0420, r.list.code[1]);
  expectAsk(w, 1010, DtcAsk::PENDING);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(0), 1020, r));   // "answered, none" is worth logging
  TEST_ASSERT_EQUAL_UINT8(DTC_MODE_PENDING, r.mode);
  TEST_ASSERT_EQUAL_UINT8(0, r.list.count);
  expectAsk(w, 1020, DtcAsk::NOTHING);
}

void test_quiet_while_nothing_changes() {
  DtcWatch w;
  settle(w, 1000, true, 2, codes(2, 0x0133, 0x0420), codes(0));
  expectAsk(w, 10999, DtcAsk::NOTHING);
  expectAsk(w, 11000, DtcAsk::LIGHT);                       // every 10 seconds
  dtcWatchOnLight(w, ElmStatus::OK, true, 2, 11000);         // same answer: no codes requested
  expectAsk(w, 11000, DtcAsk::NOTHING);
  expectAsk(w, 20999, DtcAsk::NOTHING);
  expectAsk(w, 21000, DtcAsk::LIGHT);
}

void test_light_change_reads_again_and_reports_the_new_light() {
  DtcWatch w;
  DtcReport r;
  settle(w, 1000, true, 2, codes(2, 0x0133, 0x0420), codes(0));
  expectAsk(w, 11000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, false, 2, 11000);        // the light went out, same codes
  expectAsk(w, 11000, DtcAsk::STORED);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(2, 0x0133, 0x0420), 11010, r));
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_OFF, r.light);
  expectAsk(w, 11010, DtcAsk::PENDING);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(0), 11020, r));
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_OFF, r.light);
}

void test_a_new_stored_code_is_reported_and_an_unchanged_pending_list_is_not() {
  DtcWatch w;
  DtcReport r;
  settle(w, 1000, false, 0, codes(0), codes(0));
  expectAsk(w, 11000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, true, 1, 11000);         // the light came on: one stored code
  expectAsk(w, 11000, DtcAsk::STORED);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(1, 0x0301), 11010, r));
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_ON, r.light);
  TEST_ASSERT_EQUAL_HEX16(0x0301, r.list.code[0]);
  expectAsk(w, 11010, DtcAsk::PENDING);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(0), 11020, r));   // the light changed
}

void test_unchanged_reads_report_nothing() {
  DtcWatch w;
  DtcReport r;
  settle(w, 1000, true, 2, codes(2, 0x0133, 0x0420), codes(1, 0x0171));
  expectAsk(w, 11000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, true, 3, 11000);         // the count moved, so both are read again...
  expectAsk(w, 11000, DtcAsk::STORED);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(2, 0x0420, 0x0133), 11010, r));  // ...same codes, other order
  expectAsk(w, 11010, DtcAsk::PENDING);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(1, 0x0171), 11020, r));
  expectAsk(w, 11020, DtcAsk::NOTHING);
}

void test_periodic_reread_catches_a_pending_code() {
  DtcWatch w;
  DtcReport r;
  settle(w, 1000, false, 0, codes(0), codes(0));
  // 60 s after the start the lists are read again even though the light and the count never moved
  expectAsk(w, 61000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, false, 0, 61000);
  expectAsk(w, 61000, DtcAsk::STORED);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(0), 61010, r));
  expectAsk(w, 61010, DtcAsk::PENDING);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(1, 0x0171), 61020, r));
  TEST_ASSERT_EQUAL_UINT8(DTC_MODE_PENDING, r.mode);
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_OFF, r.light);           // pending code, light still off
  TEST_ASSERT_EQUAL_HEX16(0x0171, r.list.code[0]);
}

void test_a_failed_read_reports_nothing_and_is_retried() {
  DtcWatch w;
  DtcReport r;
  dtcWatchStart(w, 1000);
  expectAsk(w, 1000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, true, 1, 1000);
  expectAsk(w, 1000, DtcAsk::STORED);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::NO_DATA, codes(0), 1100, r));   // not "no codes"
  expectAsk(w, 1100, DtcAsk::PENDING);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(0), 1200, r));
  expectAsk(w, 6099, DtcAsk::NOTHING);
  expectAsk(w, 6100, DtcAsk::STORED);                         // 5 seconds after the failure
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(1, 0x0301), 6200, r));
  TEST_ASSERT_EQUAL_HEX16(0x0301, r.list.code[0]);
}

void test_gives_up_after_three_failures_until_something_changes() {
  DtcWatch w;
  DtcReport r;
  dtcWatchStart(w, 1000);
  w.lightAtMs = 1000000;                                      // keep the light and the re-read out of this test
  w.rereadAtMs = 1000000;
  w.pending.want = false;
  expectAsk(w, 1000, DtcAsk::STORED);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::BUS_ERROR, codes(0), 1000, r));
  expectAsk(w, 6000, DtcAsk::STORED);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::BAD_FORMAT, codes(0), 6000, r));
  expectAsk(w, 11000, DtcAsk::STORED);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::NO_DATA, codes(0), 11000, r));
  expectAsk(w, 99999, DtcAsk::NOTHING);                       // third failure: stop asking
  w.lightAtMs = 100000;                                       // ...until the light or the count moves
  expectAsk(w, 100000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, true, 1, 100000);
  expectAsk(w, 100000, DtcAsk::STORED);
}

void test_light_failure_still_reads_codes_with_an_unknown_light() {
  DtcWatch w;
  DtcReport r;
  dtcWatchStart(w, 1000);
  expectAsk(w, 1000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::NO_DATA, false, 0, 1000);     // the outputs of a failed read are ignored
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_UNKNOWN, dtcWatchLight(w));
  expectAsk(w, 1000, DtcAsk::STORED);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(0), 1010, r));
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_UNKNOWN, r.light);
  expectAsk(w, 10999, DtcAsk::PENDING);                        // (pending is still waiting for its turn)
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_PENDING, ElmStatus::OK, codes(0), 11000, r));
  expectAsk(w, 11000, DtcAsk::LIGHT);                          // the light is tried again after 10 s
}

void test_a_later_light_failure_keeps_the_last_known_state() {
  DtcWatch w;
  settle(w, 1000, true, 2, codes(2, 0x0133, 0x0420), codes(0));
  expectAsk(w, 11000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::BUS_ERROR, false, 0, 11000);
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_ON, dtcWatchLight(w));     // not turned off by a failed read
  expectAsk(w, 11000, DtcAsk::NOTHING);                        // and nothing is re-read because of it
}

void test_start_again_reports_again() {
  DtcWatch w;
  DtcReport r;
  settle(w, 1000, true, 2, codes(2, 0x0133, 0x0420), codes(0));
  dtcWatchStart(w, 5000);                                      // key off, then on again
  expectAsk(w, 5000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, true, 2, 5000);
  expectAsk(w, 5000, DtcAsk::STORED);
  TEST_ASSERT_TRUE(dtcWatchOnCodes(w, DTC_MODE_STORED, ElmStatus::OK, codes(2, 0x0133, 0x0420), 5010, r));   // same list, reported again
}

void test_other_modes_are_ignored() {
  DtcWatch w;
  DtcReport r;
  dtcWatchStart(w, 1000);
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, DTC_MODE_PERMANENT, ElmStatus::OK, codes(1, 0x0420), 1000, r));
  TEST_ASSERT_FALSE(dtcWatchOnCodes(w, 0x01, ElmStatus::OK, codes(0), 1000, r));
}

void test_clock_wrap() {
  DtcWatch w;
  uint32_t t = 0xFFFFFF00u;                                    // millis() is about to wrap
  settle(w, t, false, 0, codes(0), codes(0));
  expectAsk(w, t + 9999, DtcAsk::NOTHING);                     // t + 10000 has wrapped past zero
  expectAsk(w, t + 10000, DtcAsk::LIGHT);
  dtcWatchOnLight(w, ElmStatus::OK, false, 0, t + 10000);
  expectAsk(w, t + 10000, DtcAsk::NOTHING);
}

void test_light_value_follows_what_the_car_said() {
  DtcWatch w;
  dtcWatchStart(w, 0);
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_UNKNOWN, dtcWatchLight(w));
  dtcWatchOnLight(w, ElmStatus::OK, true, 1, 0);
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_ON, dtcWatchLight(w));
  dtcWatchOnLight(w, ElmStatus::OK, false, 0, 10000);
  TEST_ASSERT_EQUAL_UINT8(DTC_LIGHT_OFF, dtcWatchLight(w));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_start_asks_the_light_first);
  RUN_TEST(test_start_reports_both_kinds_with_the_light_state);
  RUN_TEST(test_quiet_while_nothing_changes);
  RUN_TEST(test_light_change_reads_again_and_reports_the_new_light);
  RUN_TEST(test_a_new_stored_code_is_reported_and_an_unchanged_pending_list_is_not);
  RUN_TEST(test_unchanged_reads_report_nothing);
  RUN_TEST(test_periodic_reread_catches_a_pending_code);
  RUN_TEST(test_a_failed_read_reports_nothing_and_is_retried);
  RUN_TEST(test_gives_up_after_three_failures_until_something_changes);
  RUN_TEST(test_light_failure_still_reads_codes_with_an_unknown_light);
  RUN_TEST(test_a_later_light_failure_keeps_the_last_known_state);
  RUN_TEST(test_start_again_reports_again);
  RUN_TEST(test_other_modes_are_ignored);
  RUN_TEST(test_clock_wrap);
  RUN_TEST(test_light_value_follows_what_the_car_said);
  return UNITY_END();
}
