#include <unity.h>
#include <string.h>
#include "dtc_fake.h"
#include "freeze.h"
#include "dtc.h"
#include "elm_parse.h"

void setUp() {}
void tearDown() {}

// Runs a scenario's replies through the same functions the firmware uses.
struct Result {
  ElmStatus milSt; bool on; uint8_t carCount;
  ElmStatus stSt;  DtcList stored;
  ElmStatus peSt;  DtcList pending;
};

static Result run(uint8_t sc) {
  Result r = {};
  r.milSt = elmParseMil(dtcFakeReply(sc, "01011"), r.on, r.carCount);
  r.stSt = dtcParse(dtcFakeReply(sc, "03"), DTC_MODE_STORED, r.stored);
  r.peSt = dtcParse(dtcFakeReply(sc, "07"), DTC_MODE_PENDING, r.pending);
  return r;
}

void test_off_and_unknown_scenarios_give_nothing() {
  TEST_ASSERT_NULL(dtcFakeReply(0, "03"));
  TEST_ASSERT_NULL(dtcFakeReply(DTCFAKE_SCENARIOS + 1, "03"));
  TEST_ASSERT_NULL(dtcFakeReply(1, nullptr));
  TEST_ASSERT_EQUAL_STRING("", dtcFakeName(0));
  TEST_ASSERT_EQUAL_STRING("", dtcFakeName(DTCFAKE_SCENARIOS + 1));
}

void test_every_scenario_has_a_name_and_a_reply_for_each_question() {
  for (uint8_t s = 1; s <= DTCFAKE_SCENARIOS; s++) {
    TEST_ASSERT_TRUE(strlen(dtcFakeName(s)) > 10);
    TEST_ASSERT_NOT_NULL(dtcFakeReply(s, "0101"));
    TEST_ASSERT_NOT_NULL(dtcFakeReply(s, "01011"));
    TEST_ASSERT_NOT_NULL(dtcFakeReply(s, "03"));
    TEST_ASSERT_NOT_NULL(dtcFakeReply(s, "07"));
    TEST_ASSERT_NOT_NULL(dtcFakeReply(s, "020500"));
  }
}

void test_unknown_commands_get_no_data() {
  TEST_ASSERT_EQUAL_STRING("NO DATA\r\r", dtcFakeReply(1, "04"));          // clearing codes is never answered
  TEST_ASSERT_EQUAL_STRING("NO DATA\r\r", dtcFakeReply(1, "010C1"));
  TEST_ASSERT_EQUAL_STRING("NO DATA\r\r", dtcFakeReply(1, "021000"));      // a PID not in the snapshot
  TEST_ASSERT_EQUAL_STRING("NO DATA\r\r", dtcFakeReply(1, "02ZZ00"));
}

void test_scenario_1_typical_fault() {
  Result r = run(1);
  TEST_ASSERT_TRUE(r.milSt == ElmStatus::OK);
  TEST_ASSERT_TRUE(r.on);
  TEST_ASSERT_EQUAL_UINT8(2, r.carCount);
  TEST_ASSERT_TRUE(r.stSt == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(2, r.stored.count);
  TEST_ASSERT_EQUAL_HEX16(0x0420, r.stored.code[0]);
  TEST_ASSERT_EQUAL_HEX16(0x0133, r.stored.code[1]);
  TEST_ASSERT_TRUE(r.peSt == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(1, r.pending.count);
  TEST_ASSERT_EQUAL_HEX16(0x0171, r.pending.code[0]);
}

void test_scenario_2_pending_only() {
  Result r = run(2);
  TEST_ASSERT_TRUE(r.milSt == ElmStatus::OK);
  TEST_ASSERT_FALSE(r.on);
  TEST_ASSERT_EQUAL_UINT8(0, r.carCount);
  TEST_ASSERT_TRUE(r.stSt == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(0, r.stored.count);
  TEST_ASSERT_EQUAL_UINT8(1, r.pending.count);
  TEST_ASSERT_EQUAL_HEX16(0x0301, r.pending.code[0]);
}

void test_scenario_3_answered_with_no_codes() {
  Result r = run(3);
  TEST_ASSERT_TRUE(r.milSt == ElmStatus::OK);
  TEST_ASSERT_FALSE(r.on);
  TEST_ASSERT_TRUE(r.stSt == ElmStatus::OK);   TEST_ASSERT_EQUAL_UINT8(0, r.stored.count);
  TEST_ASSERT_TRUE(r.peSt == ElmStatus::OK);   TEST_ASSERT_EQUAL_UINT8(0, r.pending.count);
}

void test_scenario_4_more_codes_than_the_screen_shows_can_layout() {
  Result r = run(4);
  TEST_ASSERT_TRUE(r.on);
  TEST_ASSERT_EQUAL_UINT8(5, r.carCount);
  TEST_ASSERT_TRUE(r.stSt == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT8(5, r.stored.count);
  TEST_ASSERT_EQUAL_HEX16(0x0420, r.stored.code[0]);
  TEST_ASSERT_EQUAL_HEX16(0x0133, r.stored.code[1]);
  TEST_ASSERT_EQUAL_HEX16(0x0301, r.stored.code[2]);
  TEST_ASSERT_EQUAL_HEX16(0x0171, r.stored.code[3]);
  TEST_ASSERT_EQUAL_HEX16(0x0217, r.stored.code[4]);
  TEST_ASSERT_EQUAL_UINT8(2, r.pending.count);
  TEST_ASSERT_EQUAL_HEX16(0x0301, r.pending.code[0]);
  TEST_ASSERT_EQUAL_HEX16(0x0171, r.pending.code[1]);
}

void test_scenario_5_the_car_does_not_answer() {
  Result r = run(5);
  TEST_ASSERT_TRUE(r.milSt == ElmStatus::NO_DATA);
  TEST_ASSERT_TRUE(r.stSt == ElmStatus::NO_DATA);
  TEST_ASSERT_TRUE(r.peSt == ElmStatus::NO_DATA);
}

void test_freeze_frame_replies_parse_for_every_pid_we_ask() {
  for (uint8_t sc = 1; sc <= DTCFAKE_SCENARIOS; sc++) {
    bool has = (sc == 1 || sc == 4);
    uint8_t d[4]; uint8_t n = 0; char cmd[8];
    ElmStatus st = ElmStatus::BAD_FORMAT;
    TEST_ASSERT_TRUE(freezeRequest(FREEZE_PID_DTC, cmd, sizeof cmd));
    st = freezeParse(dtcFakeReply(sc, cmd), FREEZE_PID_DTC, d, n);
    if (!has) { TEST_ASSERT_TRUE(st != ElmStatus::OK); continue; }
    TEST_ASSERT_TRUE(st == ElmStatus::OK);
    TEST_ASSERT_EQUAL_HEX8(0x04, d[0]); TEST_ASSERT_EQUAL_HEX8(0x20, d[1]);     // belongs to P0420
    size_t count = 0;
    const uint8_t* pids = freezePids(count);
    for (size_t i = 0; i < count; i++) {
      TEST_ASSERT_TRUE(freezeRequest(pids[i], cmd, sizeof cmd));
      TEST_ASSERT_TRUE(freezeParse(dtcFakeReply(sc, cmd), pids[i], d, n) == ElmStatus::OK);   // every reading answers
      TEST_ASSERT_EQUAL_UINT8(freezeDataBytes(pids[i]), n);
    }
  }
}

void test_freeze_values() {
  uint8_t d[4]; uint8_t n = 0;
  TEST_ASSERT_TRUE(freezeParse(dtcFakeReply(1, "020C00"), 0x0C, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_UINT16(1726, ((d[0] << 8) | d[1]) / 4);
  TEST_ASSERT_TRUE(freezeParse(dtcFakeReply(1, "020500"), 0x05, d, n) == ElmStatus::OK);
  TEST_ASSERT_EQUAL_INT(83, (int)d[0] - 40);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_off_and_unknown_scenarios_give_nothing);
  RUN_TEST(test_every_scenario_has_a_name_and_a_reply_for_each_question);
  RUN_TEST(test_unknown_commands_get_no_data);
  RUN_TEST(test_scenario_1_typical_fault);
  RUN_TEST(test_scenario_2_pending_only);
  RUN_TEST(test_scenario_3_answered_with_no_codes);
  RUN_TEST(test_scenario_4_more_codes_than_the_screen_shows_can_layout);
  RUN_TEST(test_scenario_5_the_car_does_not_answer);
  RUN_TEST(test_freeze_frame_replies_parse_for_every_pid_we_ask);
  RUN_TEST(test_freeze_values);
  return UNITY_END();
}
