#include <unity.h>
#include <stdio.h>
#include <string.h>
#include "dtc.h"
#include "logfmt.h"
#include "preroll.h"

void setUp() {}
void tearDown() {}

static void fmt(uint16_t code, char* out) { dtcFormat(code, out); }

static void assertCode(const DtcList& l, uint8_t i, const char* expected) {
  char t[6];
  TEST_ASSERT_TRUE(i < l.count);
  fmt(l.code[i], t);
  TEST_ASSERT_EQUAL_STRING(expected, t);
}

// ---- code text ----
void test_format_powertrain_codes() {
  char t[6];
  fmt(0x0301, t); TEST_ASSERT_EQUAL_STRING("P0301", t);
  fmt(0x0420, t); TEST_ASSERT_EQUAL_STRING("P0420", t);
  fmt(0x1131, t); TEST_ASSERT_EQUAL_STRING("P1131", t);   // maker-specific
  fmt(0x2123, t); TEST_ASSERT_EQUAL_STRING("P2123", t);
  fmt(0x3123, t); TEST_ASSERT_EQUAL_STRING("P3123", t);
  fmt(0x01AF, t); TEST_ASSERT_EQUAL_STRING("P01AF", t);   // hex digits are upper case
}
void test_format_other_systems() {
  char t[6];
  fmt(0x4123, t); TEST_ASSERT_EQUAL_STRING("C0123", t);
  fmt(0x8123, t); TEST_ASSERT_EQUAL_STRING("B0123", t);
  fmt(0xC123, t); TEST_ASSERT_EQUAL_STRING("U0123", t);
}

// ---- requests ----
void test_request_text() {
  char b[4];
  TEST_ASSERT_TRUE(dtcRequest(DTC_MODE_STORED, b, sizeof b));    TEST_ASSERT_EQUAL_STRING("03", b);
  TEST_ASSERT_TRUE(dtcRequest(DTC_MODE_PENDING, b, sizeof b));   TEST_ASSERT_EQUAL_STRING("07", b);
  TEST_ASSERT_TRUE(dtcRequest(DTC_MODE_PERMANENT, b, sizeof b)); TEST_ASSERT_EQUAL_STRING("0A", b);
}
void test_request_rejects_other_modes_and_small_buffers() {
  char b[4];
  TEST_ASSERT_FALSE(dtcRequest(0x04, b, sizeof b));   // clearing codes is not offered
  TEST_ASSERT_FALSE(dtcRequest(0x01, b, sizeof b));
  TEST_ASSERT_FALSE(dtcRequest(DTC_MODE_STORED, b, 2));
  TEST_ASSERT_FALSE(dtcRequest(DTC_MODE_STORED, nullptr, 4));
}

// ---- older cars: three padded pairs per frame ----
void test_older_car_two_codes() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("43 01 33 04 20 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(2, l.count);
  assertCode(l, 0, "P0133");
  assertCode(l, 1, "P0420");
  TEST_ASSERT_FALSE(l.overflow);
}
void test_older_car_no_codes_is_ok_with_zero() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("43 00 00 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(0, l.count);
}
void test_older_car_compact_lower_case_and_echo() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("03\r43030100000000\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(1, l.count);
  assertCode(l, 0, "P0301");
  TEST_ASSERT_TRUE(dtcParse("43 03 01 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_TRUE(dtcParse("4301 33 0420 0000\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(2, l.count);
}
void test_searching_text_is_ignored() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("SEARCHING...\r43 01 71 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(1, l.count);
  assertCode(l, 0, "P0171");
}
void test_older_car_several_frames() {
  DtcList l;   // two modules, one frame each
  TEST_ASSERT_TRUE(dtcParse("43 01 33 00 00 00 00\r43 07 00 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(2, l.count);
  assertCode(l, 0, "P0133");
  assertCode(l, 1, "P0700");
}
void test_same_code_from_two_modules_counts_once() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("43 03 01 00 00 00 00\r43 03 01 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(1, l.count);
}

// ---- CAN cars: a count byte first ----
void test_can_two_codes() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("43 02 01 33 04 20\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(2, l.count);
  assertCode(l, 0, "P0133");
  assertCode(l, 1, "P0420");
}
void test_can_no_codes() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("43 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(0, l.count);
}
void test_can_numbered_lines_with_padding() {
  DtcList l;   // length line, then frames 0: and 1: (the last one padded with zeros)
  const char* raw = "00A\r0: 43 04 01 33 04 20\r1: 03 01 01 71 00 00 00\r\r>";
  TEST_ASSERT_TRUE(dtcParse(raw, DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(4, l.count);
  assertCode(l, 0, "P0133");
  assertCode(l, 1, "P0420");
  assertCode(l, 2, "P0301");
  assertCode(l, 3, "P0171");
}

// ---- the other modes ----
void test_pending_and_permanent_use_their_own_reply_byte() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("47 01 71 00 00 00 00\r\r>", DTC_MODE_PENDING, l) == ElmStatus::OK);
  assertCode(l, 0, "P0171");
  TEST_ASSERT_TRUE(dtcParse("4A 04 20 00 00 00 00\r\r>", DTC_MODE_PERMANENT, l) == ElmStatus::OK);
  assertCode(l, 0, "P0420");
}
void test_reply_for_another_mode_is_not_accepted() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("47 01 71 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::BAD_FORMAT);
}

// ---- failures must never look like "no codes" ----
void test_failures_leave_the_list_alone() {
  DtcList l;
  l.count = 3; l.code[0] = 0x0301; l.overflow = true;
  TEST_ASSERT_TRUE(dtcParse("NO DATA\r\r>", DTC_MODE_STORED, l) == ElmStatus::NO_DATA);
  TEST_ASSERT_EQUAL_UINT8(3, l.count);
  TEST_ASSERT_EQUAL_HEX16(0x0301, l.code[0]);
  TEST_ASSERT_TRUE(l.overflow);
}
void test_failure_statuses() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("UNABLE TO CONNECT\r\r>", DTC_MODE_STORED, l) == ElmStatus::UNABLE_TO_CONNECT);
  TEST_ASSERT_TRUE(dtcParse("BUS INIT: ...ERROR\r\r>", DTC_MODE_STORED, l) == ElmStatus::BUS_ERROR);
  TEST_ASSERT_TRUE(dtcParse("CAN ERROR\r\r>", DTC_MODE_STORED, l) == ElmStatus::BUS_ERROR);
  TEST_ASSERT_TRUE(dtcParse("?\r\r>", DTC_MODE_STORED, l) == ElmStatus::UNKNOWN_COMMAND);
  TEST_ASSERT_TRUE(dtcParse("7F 03 11\r\r>", DTC_MODE_STORED, l) == ElmStatus::NEGATIVE_RESPONSE);
}
void test_garbage_and_empty() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("", DTC_MODE_STORED, l) == ElmStatus::BAD_FORMAT);
  TEST_ASSERT_TRUE(dtcParse(">", DTC_MODE_STORED, l) == ElmStatus::BAD_FORMAT);
  TEST_ASSERT_TRUE(dtcParse("hello world", DTC_MODE_STORED, l) == ElmStatus::BAD_FORMAT);
  TEST_ASSERT_TRUE(dtcParse("43", DTC_MODE_STORED, l) == ElmStatus::BAD_FORMAT);   // truncated
  TEST_ASSERT_TRUE(dtcParse(nullptr, DTC_MODE_STORED, l) == ElmStatus::BAD_FORMAT);
  TEST_ASSERT_TRUE(dtcParse("43 00 00\r>", 0x04, l) == ElmStatus::BAD_FORMAT);     // mode not offered
}
void test_a_good_frame_wins_over_an_error_line() {
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse("BUFFER FULL\r43 01 33 00 00 00 00\r\r>", DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(1, l.count);
}

// ---- too many codes ----
void test_overflow_keeps_the_first_codes_and_says_so() {
  // CAN frame: count 17, then 17 different codes P0301..P0311 style
  char raw[200] = "43 11";
  size_t n = strlen(raw);
  for (int i = 0; i < 17; i++) n += (size_t)snprintf(raw + n, sizeof raw - n, " 03 %02X", 1 + i);
  DtcList l;
  TEST_ASSERT_TRUE(dtcParse(raw, DTC_MODE_STORED, l) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(DTC_MAX, l.count);
  TEST_ASSERT_TRUE(l.overflow);
  assertCode(l, 0, "P0301");
}

// ---- descriptions ----
void test_known_and_unknown_descriptions() {
  TEST_ASSERT_EQUAL_STRING("Cylinder 1 misfire", dtcDescribe(0x0301));
  TEST_ASSERT_EQUAL_STRING("Catalytic converter weak (bank 1)", dtcDescribe(0x0420));
  TEST_ASSERT_EQUAL_STRING("Front oxygen sensor slow (bank 1)", dtcDescribe(0x0133));
  TEST_ASSERT_EQUAL_STRING("Rear oxygen sensor dead (bank 1)", dtcDescribe(0x0140));   // codes count in decimal digits: 0139 then 0140
  TEST_ASSERT_EQUAL_STRING("Rear oxygen sensor heater (bank 2)", dtcDescribe(0x0161));
  TEST_ASSERT_NULL(dtcDescribe(0x1131));   // maker-specific, not in the table
  TEST_ASSERT_NULL(dtcDescribe(0x0000));
  TEST_ASSERT_NULL(dtcDescribe(0xFFFF));
}
void test_table_is_sorted_unique_and_fits_the_screen() {
  TEST_ASSERT_TRUE(dtcDescriptionCount() > 50);
  for (size_t i = 0; i < dtcDescriptionCount(); i++) {
    const char* t = dtcDescriptionText(i);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_TRUE(strlen(t) >= 1 && strlen(t) <= 38);
    if (i > 0) TEST_ASSERT_TRUE(dtcDescriptionCode(i - 1) < dtcDescriptionCode(i));   // sorted, no duplicates
    TEST_ASSERT_EQUAL_STRING(t, dtcDescribe(dtcDescriptionCode(i)));                  // every entry is findable
  }
}

void test_log_record_holds_a_full_code_list() {
  TEST_ASSERT_EQUAL_UINT8(DTC_MAX, LOG_DTC_MAX_CODES);
  TEST_ASSERT_EQUAL_UINT8(DTC_MODE_STORED, 0x03);
  // the biggest code report must also fit a pre-roll slot, in case one is ever buffered there
  TEST_ASSERT_TRUE(LOG_HEADER_BYTES + DTC_HEADER_BYTES + 2 * LOG_DTC_MAX_CODES + LOG_CRC_BYTES <= PREROLL_SLOT_BYTES);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_log_record_holds_a_full_code_list);
  RUN_TEST(test_format_powertrain_codes);
  RUN_TEST(test_format_other_systems);
  RUN_TEST(test_request_text);
  RUN_TEST(test_request_rejects_other_modes_and_small_buffers);
  RUN_TEST(test_older_car_two_codes);
  RUN_TEST(test_older_car_no_codes_is_ok_with_zero);
  RUN_TEST(test_older_car_compact_lower_case_and_echo);
  RUN_TEST(test_searching_text_is_ignored);
  RUN_TEST(test_older_car_several_frames);
  RUN_TEST(test_same_code_from_two_modules_counts_once);
  RUN_TEST(test_can_two_codes);
  RUN_TEST(test_can_no_codes);
  RUN_TEST(test_can_numbered_lines_with_padding);
  RUN_TEST(test_pending_and_permanent_use_their_own_reply_byte);
  RUN_TEST(test_reply_for_another_mode_is_not_accepted);
  RUN_TEST(test_failures_leave_the_list_alone);
  RUN_TEST(test_failure_statuses);
  RUN_TEST(test_garbage_and_empty);
  RUN_TEST(test_a_good_frame_wins_over_an_error_line);
  RUN_TEST(test_overflow_keeps_the_first_codes_and_says_so);
  RUN_TEST(test_known_and_unknown_descriptions);
  RUN_TEST(test_table_is_sorted_unique_and_fits_the_screen);
  return UNITY_END();
}
