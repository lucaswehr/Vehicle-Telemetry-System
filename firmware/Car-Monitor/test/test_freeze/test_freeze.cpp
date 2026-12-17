#include <unity.h>
#include <string.h>
#include "freeze.h"
#include "preroll.h"

void setUp() {}
void tearDown() {}

static DtcList codes(uint8_t n, uint16_t a = 0, uint16_t b = 0) {
  DtcList l; l.count = n; l.code[0] = a; l.code[1] = b; return l;
}

// ----- the list of readings -----
void test_pid_list_matches_the_record_size_and_is_known() {
  size_t n = 0;
  const uint8_t* p = freezePids(n);
  TEST_ASSERT_EQUAL_UINT32(FREEZE_MAX_ITEMS, n);
  for (size_t i = 0; i < n; i++) {
    uint8_t bytes = freezeDataBytes(p[i]);
    TEST_ASSERT_TRUE(bytes >= 1 && bytes <= FREEZE_ITEM_MAX);
    for (size_t j = i + 1; j < n; j++) TEST_ASSERT_TRUE(p[i] != p[j]);      // no PID twice
  }
  TEST_ASSERT_EQUAL_UINT8(2, freezeDataBytes(FREEZE_PID_DTC));
  TEST_ASSERT_EQUAL_UINT8(0, freezeDataBytes(0x10));                       // a PID we do not keep
}

void test_largest_record_fits_a_pre_roll_slot() {
  TEST_ASSERT_TRUE(LOG_HEADER_BYTES + FREEZE_HEADER_BYTES + FREEZE_MAX_ITEMS * (2 + FREEZE_ITEM_MAX) + LOG_CRC_BYTES <= PREROLL_SLOT_BYTES);
}

// ----- requests -----
void test_requests() {
  char c[8];
  TEST_ASSERT_TRUE(freezeRequest(0x0C, c, sizeof c));  TEST_ASSERT_EQUAL_STRING("020C00", c);
  TEST_ASSERT_TRUE(freezeRequest(0x02, c, sizeof c));  TEST_ASSERT_EQUAL_STRING("020200", c);
  TEST_ASSERT_TRUE(freezeRequest(0x05, c, sizeof c));  TEST_ASSERT_EQUAL_STRING("020500", c);
  TEST_ASSERT_FALSE(freezeRequest(0x10, c, sizeof c));                      // not kept
  TEST_ASSERT_FALSE(freezeRequest(0x0C, c, 6));                             // too small
  TEST_ASSERT_FALSE(freezeRequest(0x0C, nullptr, 8));
}

// ----- replies -----
void test_parse_one_byte_reading() {
  uint8_t d[4] = {9, 9, 9, 9}; uint8_t n = 0;
  TEST_ASSERT_TRUE(freezeParse("42 05 00 7B\r\r>", 0x05, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(1, n);
  TEST_ASSERT_EQUAL_HEX8(0x7B, d[0]);
}

void test_parse_two_byte_reading_and_the_trigger_code() {
  uint8_t d[4]; uint8_t n = 0;
  TEST_ASSERT_TRUE(freezeParse("42 0C 00 1A F8\r\r>", 0x0C, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(2, n);
  TEST_ASSERT_EQUAL_HEX8(0x1A, d[0]); TEST_ASSERT_EQUAL_HEX8(0xF8, d[1]);
  TEST_ASSERT_TRUE(freezeParse("42 02 00 04 20\r\r>", FREEZE_PID_DTC, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_HEX8(0x04, d[0]); TEST_ASSERT_EQUAL_HEX8(0x20, d[1]);
}

void test_parse_tolerates_echo_search_lowercase_and_several_modules() {
  uint8_t d[4]; uint8_t n = 0;
  TEST_ASSERT_TRUE(freezeParse("020500\rSEARCHING...\r42 05 00 7b\r>", 0x05, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_HEX8(0x7B, d[0]);
  TEST_ASSERT_TRUE(freezeParse("42 05 00 7B\r42 05 00 7C\r>", 0x05, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_HEX8(0x7B, d[0]);                                       // the first answer wins
}

void test_parse_failures_leave_outputs_untouched() {
  uint8_t d[4] = {1, 2, 3, 4}; uint8_t n = 7;
  TEST_ASSERT_TRUE(freezeParse("NO DATA\r>", 0x05, d, n) == ElmStatus::NO_DATA);
  TEST_ASSERT_TRUE(freezeParse("7F 02 12\r>", 0x05, d, n) == ElmStatus::NEGATIVE_RESPONSE);
  TEST_ASSERT_TRUE(freezeParse("41 05 7B\r>", 0x05, d, n) == ElmStatus::BAD_FORMAT);     // a mode 01 answer is not a freeze frame
  TEST_ASSERT_TRUE(freezeParse("42 0D 00 10\r>", 0x05, d, n) == ElmStatus::WRONG_PID);
  TEST_ASSERT_TRUE(freezeParse("42 0C 00 1A\r>", 0x0C, d, n) == ElmStatus::BAD_FORMAT);  // one byte short
  TEST_ASSERT_TRUE(freezeParse("", 0x05, d, n) == ElmStatus::BAD_FORMAT);
  TEST_ASSERT_TRUE(freezeParse("CAN ERROR\r>", 0x05, d, n) == ElmStatus::BUS_ERROR);
  TEST_ASSERT_TRUE(freezeParse("42 10 00 01 02\r>", 0x10, d, n) == ElmStatus::UNSUPPORTED_PID);
  TEST_ASSERT_EQUAL_UINT8(7, n);
  TEST_ASSERT_EQUAL_HEX8(1, d[0]); TEST_ASSERT_EQUAL_HEX8(4, d[3]);
}

// ----- building a record -----
void test_building_a_record() {
  FreezeRecord f; freezeBegin(f);
  TEST_ASSERT_FALSE(freezeWorthLogging(f));                                 // nothing answered
  uint8_t code[2] = {0x04, 0x20}; freezeSetCode(f, code);
  TEST_ASSERT_EQUAL_HEX16(0x0420, f.code);
  uint8_t one[1] = {0x7B}, two[2] = {0x1A, 0xF8};
  TEST_ASSERT_TRUE(freezeAddItem(f, 0x05, one, 1));
  TEST_ASSERT_TRUE(freezeAddItem(f, 0x0C, two, 2));
  TEST_ASSERT_EQUAL_UINT8(2, f.count);
  TEST_ASSERT_EQUAL_HEX8(0, f.item[0].raw[1]);                              // the unused byte is zero
  TEST_ASSERT_FALSE(freezeAddItem(f, 0x05, one, 0));
  TEST_ASSERT_FALSE(freezeAddItem(f, 0x05, one, 3));
  TEST_ASSERT_TRUE(freezeWorthLogging(f));
  for (int i = 0; i < 20; i++) freezeAddItem(f, 0x05, one, 1);
  TEST_ASSERT_EQUAL_UINT8(FREEZE_MAX_ITEMS, f.count);                       // full: extra items are refused
}

void test_a_record_with_only_readings_or_only_a_code_is_worth_logging() {
  FreezeRecord f; freezeBegin(f);
  uint8_t one[1] = {0x7B};
  freezeAddItem(f, 0x05, one, 1);
  TEST_ASSERT_TRUE(freezeWorthLogging(f));
  freezeBegin(f);
  uint8_t code[2] = {0x01, 0x33}; freezeSetCode(f, code);
  TEST_ASSERT_TRUE(freezeWorthLogging(f));
}

// ----- the trigger -----
void test_trigger_fires_once_per_stored_list() {
  FreezeTrigger t; freezeTriggerReset(t);
  TEST_ASSERT_FALSE(freezeNeeded(t, codes(0)));                             // no codes: nothing to snapshot
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(1, 0x0420)));
  TEST_ASSERT_FALSE(freezeNeeded(t, codes(1, 0x0420)));                     // same list: not again
  TEST_ASSERT_FALSE(freezeNeeded(t, codes(1, 0x0420)));
}

void test_trigger_fires_again_when_the_list_changes_in_any_way() {
  FreezeTrigger t; freezeTriggerReset(t);
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(1, 0x0420)));
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(2, 0x0420, 0x0133)));              // a code was added
  TEST_ASSERT_FALSE(freezeNeeded(t, codes(2, 0x0133, 0x0420)));             // same codes, other order
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(1, 0x0133)));                      // one was removed
}

void test_trigger_rearms_after_codes_are_cleared_and_on_key_on() {
  FreezeTrigger t; freezeTriggerReset(t);
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(1, 0x0420)));
  TEST_ASSERT_FALSE(freezeNeeded(t, codes(0)));                             // cleared
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(1, 0x0420)));                      // the same code came back: a new snapshot
  freezeTriggerReset(t);                                                    // new key-on
  TEST_ASSERT_TRUE(freezeNeeded(t, codes(1, 0x0420)));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_pid_list_matches_the_record_size_and_is_known);
  RUN_TEST(test_largest_record_fits_a_pre_roll_slot);
  RUN_TEST(test_requests);
  RUN_TEST(test_parse_one_byte_reading);
  RUN_TEST(test_parse_two_byte_reading_and_the_trigger_code);
  RUN_TEST(test_parse_tolerates_echo_search_lowercase_and_several_modules);
  RUN_TEST(test_parse_failures_leave_outputs_untouched);
  RUN_TEST(test_building_a_record);
  RUN_TEST(test_a_record_with_only_readings_or_only_a_code_is_worth_logging);
  RUN_TEST(test_trigger_fires_once_per_stored_list);
  RUN_TEST(test_trigger_fires_again_when_the_list_changes_in_any_way);
  RUN_TEST(test_trigger_rearms_after_codes_are_cleared_and_on_key_on);
  return UNITY_END();
}
