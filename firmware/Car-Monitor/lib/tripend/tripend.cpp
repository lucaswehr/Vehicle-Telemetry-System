#include "tripend.h"

bool tripIsMoving(bool fixGood, float speedMph, bool keyOff, float thresholdMph) {
  if (fixGood) return speedMph > thresholdMph;
  return !keyOff;
}

void tripEndStart(TripEnd& t, uint32_t nowMs, bool keyOff) {
  t.lastMoveMs = nowMs;
  t.keyOff = keyOff;
  t.keyOffSinceMs = nowMs;
}

bool tripEndUpdate(TripEnd& t, uint32_t nowMs, bool moving, bool keyOff) {
  if (moving) t.lastMoveMs = nowMs;
  if (keyOff && !t.keyOff) t.keyOffSinceMs = nowMs;
  t.keyOff = keyOff;
  if (moving) return false;

  uint32_t still = nowMs - t.lastMoveMs;
  if (still >= TRIP_END_IDLE_MS) return true;
  if (keyOff && still >= TRIP_END_KEY_OFF_MS && (nowMs - t.keyOffSinceMs) >= TRIP_END_KEY_OFF_MS) return true;
  return false;
}
