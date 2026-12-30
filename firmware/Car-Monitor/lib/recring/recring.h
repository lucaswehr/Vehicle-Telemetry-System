#pragma once
#include <stdint.h>
#include <stddef.h>
#include <atomic>

// A queue of small messages between two tasks: one task pushes (the main loop), one pops (the SD card task).
// Pure code with no Arduino calls, so it runs in native tests.
//
// Why a byte ring and not a FreeRTOS queue: the messages are the log records, which differ in length, and the
// ring has to hold about 15 seconds of them (a few KB). A queue of fixed 80-byte slots would waste most of that.
//
// Safe for exactly ONE pusher and ONE popper with no lock: the pusher only writes `head`, the popper only
// writes `tail`, and each reads the other's with acquire/release ordering so a message is fully written before
// the popper can see it. The size must be a power of two (the indices count up forever and wrap at 2^32).
//
// Each message is stored as [length][kind][payload...]. `kind` is chosen by the caller (record, open, end...).
constexpr size_t RECRING_MAX_PAYLOAD = 200;      // largest message; must be >= the largest encoded log record

struct RecRing {
  uint8_t* data = nullptr;
  uint32_t mask = 0;                             // size - 1
  std::atomic<uint32_t> head{0};                 // total bytes ever pushed (pusher writes)
  std::atomic<uint32_t> tail{0};                 // total bytes ever popped (popper writes)
  std::atomic<uint32_t> peak{0};                 // most bytes ever waiting (pusher writes)
  std::atomic<uint32_t> rejected{0};             // messages refused because the ring was full (pusher writes)
};

// `size` must be a power of two, at least 2 * (RECRING_MAX_PAYLOAD + 2). Returns false otherwise.
bool recRingInit(RecRing& r, uint8_t* storage, uint32_t size);

// Pusher only. Returns false (and counts a rejection) if the message does not fit right now or is too long.
bool recRingPush(RecRing& r, uint8_t kind, const uint8_t* payload, size_t n);

// Popper only. `out` must hold RECRING_MAX_PAYLOAD bytes. Returns false when empty.
bool recRingPop(RecRing& r, uint8_t& kind, uint8_t* out, size_t& n);

// Either task: bytes waiting now (a snapshot, may be out of date by the time it is used).
uint32_t recRingUsed(const RecRing& r);
uint32_t recRingFree(const RecRing& r);
uint32_t recRingPeek(const RecRing& r);          // bytes waiting at the worst moment so far (the high-water mark)
uint32_t recRingRejected(const RecRing& r);      // messages refused so far
void     recRingResetStats(RecRing& r);          // clears peak and rejected (call from the pusher or while idle)
