#include "liveness.h"

bool beatIsStale(uint32_t nowMs, uint32_t lastBeatMs, uint32_t limitMs) {
  uint32_t age = nowMs - lastBeatMs;
  if (age >= 0x80000000UL) return false;     // the beat is a moment AHEAD of "now": fresh
  return age > limitMs;
}
