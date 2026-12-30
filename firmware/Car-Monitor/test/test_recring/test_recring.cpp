#include <unity.h>
#include <string.h>
#include <thread>
#include "recring.h"

static uint8_t store[1024];
static RecRing ring;

void setUp() { TEST_ASSERT_TRUE(recRingInit(ring, store, sizeof store)); }
void tearDown() {}

static bool popInto(uint8_t& kind, uint8_t* out, size_t& n) { return recRingPop(ring, kind, out, n); }

void test_init_rejects_bad_sizes() {
  RecRing r;
  TEST_ASSERT_FALSE(recRingInit(r, store, 1000));      // not a power of two
  TEST_ASSERT_FALSE(recRingInit(r, store, 256));       // too small to hold two biggest messages
  TEST_ASSERT_FALSE(recRingInit(r, nullptr, 1024));
}
void test_empty_pop_fails() {
  uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
  TEST_ASSERT_FALSE(popInto(kind, out, n));
  TEST_ASSERT_EQUAL_UINT32(0, recRingUsed(ring));
}
void test_round_trip_keeps_kind_length_and_bytes() {
  uint8_t msg[5] = {1, 2, 3, 4, 5}, out[RECRING_MAX_PAYLOAD], kind = 0; size_t n = 0;
  TEST_ASSERT_TRUE(recRingPush(ring, 7, msg, sizeof msg));
  TEST_ASSERT_EQUAL_UINT32(7, recRingUsed(ring));      // 5 bytes + 2 for length and kind
  TEST_ASSERT_TRUE(popInto(kind, out, n));
  TEST_ASSERT_EQUAL_UINT8(7, kind);
  TEST_ASSERT_EQUAL_UINT32(5, n);
  TEST_ASSERT_EQUAL_MEMORY(msg, out, 5);
  TEST_ASSERT_EQUAL_UINT32(0, recRingUsed(ring));
}
void test_zero_length_message_is_allowed() {
  uint8_t out[RECRING_MAX_PAYLOAD], kind = 0; size_t n = 99;
  TEST_ASSERT_TRUE(recRingPush(ring, 2, nullptr, 0));
  TEST_ASSERT_TRUE(popInto(kind, out, n));
  TEST_ASSERT_EQUAL_UINT8(2, kind);
  TEST_ASSERT_EQUAL_UINT32(0, n);
}
void test_messages_come_out_in_order() {
  for (uint8_t i = 0; i < 20; i++) { uint8_t m[3] = {i, (uint8_t)(i * 2), (uint8_t)(i * 3)}; TEST_ASSERT_TRUE(recRingPush(ring, i, m, 3)); }
  for (uint8_t i = 0; i < 20; i++) {
    uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
    TEST_ASSERT_TRUE(popInto(kind, out, n));
    TEST_ASSERT_EQUAL_UINT8(i, kind); TEST_ASSERT_EQUAL_UINT8(i, out[0]); TEST_ASSERT_EQUAL_UINT8(i * 3, out[2]);
  }
}
void test_full_ring_refuses_and_counts_without_damage() {
  uint8_t m[100]; memset(m, 0xAB, sizeof m);
  int pushed = 0;
  while (recRingPush(ring, 1, m, sizeof m)) pushed++;
  TEST_ASSERT_EQUAL_INT(10, pushed);                   // 10 x 102 = 1020 of 1024 bytes
  TEST_ASSERT_EQUAL_UINT32(1, recRingRejected(ring));
  TEST_ASSERT_FALSE(recRingPush(ring, 1, m, sizeof m));
  TEST_ASSERT_EQUAL_UINT32(2, recRingRejected(ring));
  for (int i = 0; i < pushed; i++) {
    uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
    TEST_ASSERT_TRUE(popInto(kind, out, n));
    TEST_ASSERT_EQUAL_UINT32(100, n); TEST_ASSERT_EQUAL_UINT8(0xAB, out[99]);
  }
  uint8_t o[RECRING_MAX_PAYLOAD], k; size_t n;
  TEST_ASSERT_FALSE(popInto(k, o, n));
}
void test_space_comes_back_after_popping() {
  uint8_t m[100] = {0};
  while (recRingPush(ring, 1, m, sizeof m)) {}
  uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
  TEST_ASSERT_TRUE(popInto(kind, out, n));
  TEST_ASSERT_TRUE(recRingPush(ring, 1, m, sizeof m));
}
void test_too_long_message_is_refused() {
  uint8_t m[RECRING_MAX_PAYLOAD + 1] = {0};
  TEST_ASSERT_FALSE(recRingPush(ring, 1, m, sizeof m));
  TEST_ASSERT_EQUAL_UINT32(1, recRingRejected(ring));
  TEST_ASSERT_EQUAL_UINT32(0, recRingUsed(ring));
  TEST_ASSERT_TRUE(recRingPush(ring, 1, m, RECRING_MAX_PAYLOAD));   // exactly the maximum is fine
}
void test_wraps_around_many_times() {
  uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
  for (uint32_t i = 0; i < 5000; i++) {
    uint8_t len = (uint8_t)(1 + i % 150), m[150];
    for (uint8_t j = 0; j < len; j++) m[j] = (uint8_t)(i + j);
    TEST_ASSERT_TRUE(recRingPush(ring, (uint8_t)i, m, len));
    TEST_ASSERT_TRUE(popInto(kind, out, n));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)i, kind);
    TEST_ASSERT_EQUAL_UINT32(len, n);
    TEST_ASSERT_EQUAL_MEMORY(m, out, len);
  }
}
void test_index_wrap_at_2_to_the_32() {
  ring.head.store(0xFFFFFF00u); ring.tail.store(0xFFFFFF00u);       // 256 bytes before the counters wrap
  uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
  for (uint32_t i = 0; i < 40; i++) {
    uint8_t m[40]; memset(m, (int)i, sizeof m);
    TEST_ASSERT_TRUE(recRingPush(ring, 1, m, sizeof m));
    TEST_ASSERT_TRUE(popInto(kind, out, n));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)i, out[39]);
  }
  TEST_ASSERT_TRUE(ring.head.load() < 0x1000u);                     // it did wrap
}
void test_peak_and_reset() {
  uint8_t m[50] = {0}, out[RECRING_MAX_PAYLOAD], kind; size_t n;
  for (int i = 0; i < 4; i++) recRingPush(ring, 1, m, sizeof m);
  TEST_ASSERT_EQUAL_UINT32(208, recRingPeek(ring));
  while (popInto(kind, out, n)) {}
  recRingPush(ring, 1, m, sizeof m);
  TEST_ASSERT_EQUAL_UINT32(208, recRingPeek(ring));                 // the high-water mark stays
  recRingResetStats(ring);
  TEST_ASSERT_EQUAL_UINT32(0, recRingPeek(ring));
  TEST_ASSERT_EQUAL_UINT32(0, recRingRejected(ring));
}
void test_two_threads_nothing_lost_or_reordered() {
  static uint8_t big[4096]; RecRing r; recRingInit(r, big, sizeof big);
  const uint32_t TOTAL = 200000; uint32_t bad = 0, got = 0;
  std::thread pusher([&] {
    for (uint32_t i = 0; i < TOTAL;) {
      uint8_t m[8]; memcpy(m, &i, 4); memcpy(m + 4, &i, 4);
      if (recRingPush(r, 1, m, 8)) i++;
    }
  });
  std::thread popper([&] {
    uint8_t out[RECRING_MAX_PAYLOAD], kind; size_t n;
    while (got < TOTAL) {
      if (!recRingPop(r, kind, out, n)) continue;
      uint32_t a, b; memcpy(&a, out, 4); memcpy(&b, out + 4, 4);
      if (n != 8 || a != got || b != got) bad++;
      got++;
    }
  });
  pusher.join(); popper.join();
  TEST_ASSERT_EQUAL_UINT32(0, bad);
  TEST_ASSERT_EQUAL_UINT32(TOTAL, got);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_init_rejects_bad_sizes);
  RUN_TEST(test_empty_pop_fails);
  RUN_TEST(test_round_trip_keeps_kind_length_and_bytes);
  RUN_TEST(test_zero_length_message_is_allowed);
  RUN_TEST(test_messages_come_out_in_order);
  RUN_TEST(test_full_ring_refuses_and_counts_without_damage);
  RUN_TEST(test_space_comes_back_after_popping);
  RUN_TEST(test_too_long_message_is_refused);
  RUN_TEST(test_wraps_around_many_times);
  RUN_TEST(test_index_wrap_at_2_to_the_32);
  RUN_TEST(test_peak_and_reset);
  RUN_TEST(test_two_threads_nothing_lost_or_reordered);
  return UNITY_END();
}
