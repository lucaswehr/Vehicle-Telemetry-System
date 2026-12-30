#include "recring.h"

bool recRingInit(RecRing& r, uint8_t* storage, uint32_t size) {
  if (!storage || size < 2 * (RECRING_MAX_PAYLOAD + 2) || (size & (size - 1)) != 0) return false;
  r.data = storage;
  r.mask = size - 1;
  r.head.store(0, std::memory_order_relaxed);
  r.tail.store(0, std::memory_order_relaxed);
  r.peak.store(0, std::memory_order_relaxed);
  r.rejected.store(0, std::memory_order_relaxed);
  return true;
}

bool recRingPush(RecRing& r, uint8_t kind, const uint8_t* payload, size_t n) {
  if (n > RECRING_MAX_PAYLOAD || (n > 0 && !payload)) {
    r.rejected.store(r.rejected.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    return false;
  }
  uint32_t head = r.head.load(std::memory_order_relaxed);
  uint32_t tail = r.tail.load(std::memory_order_acquire);
  uint32_t used = head - tail;
  uint32_t need = (uint32_t)n + 2;
  if (used + need > r.mask + 1) {
    r.rejected.store(r.rejected.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    return false;
  }
  r.data[head & r.mask] = (uint8_t)n;
  r.data[(head + 1) & r.mask] = kind;
  for (size_t i = 0; i < n; i++) r.data[(head + 2 + i) & r.mask] = payload[i];
  if (used + need > r.peak.load(std::memory_order_relaxed)) r.peak.store(used + need, std::memory_order_relaxed);
  r.head.store(head + need, std::memory_order_release);     // the popper can see the message only after this
  return true;
}

bool recRingPop(RecRing& r, uint8_t& kind, uint8_t* out, size_t& n) {
  uint32_t tail = r.tail.load(std::memory_order_relaxed);
  uint32_t head = r.head.load(std::memory_order_acquire);
  if (head == tail) return false;
  size_t len = r.data[tail & r.mask];
  kind = r.data[(tail + 1) & r.mask];
  for (size_t i = 0; i < len; i++) out[i] = r.data[(tail + 2 + i) & r.mask];
  n = len;
  r.tail.store(tail + (uint32_t)len + 2, std::memory_order_release);   // the pusher may reuse the space after this
  return true;
}

uint32_t recRingUsed(const RecRing& r) {
  uint32_t tail = r.tail.load(std::memory_order_acquire);
  uint32_t head = r.head.load(std::memory_order_acquire);
  return head - tail;
}
uint32_t recRingFree(const RecRing& r) { return r.mask + 1 - recRingUsed(r); }
uint32_t recRingPeek(const RecRing& r) { return r.peak.load(std::memory_order_relaxed); }
uint32_t recRingRejected(const RecRing& r) { return r.rejected.load(std::memory_order_relaxed); }
void recRingResetStats(RecRing& r) {
  r.peak.store(0, std::memory_order_relaxed);
  r.rejected.store(0, std::memory_order_relaxed);
}
