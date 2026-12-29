#pragma once
#include <stdint.h>

// Decides when a drive is over, so the logger can close the trip file instead of logging a parked car all night.
// Pure logic (no Arduino calls), so it runs in native tests.
//
// A trip ends when the car has not moved and either
//   - the key has been off for TRIP_END_KEY_OFF_MS (the OBD adapter stopped getting answers), or
//   - it has been still for TRIP_END_IDLE_MS, whatever the key says (for example the adapter is not connected).
// A long red light (a minute or two, key on) does not end a trip.
constexpr float    TRIP_END_MOVING_MPH = 2.0f;        // faster than this counts as moving
constexpr uint32_t TRIP_END_KEY_OFF_MS = 120000UL;    // 2 minutes
constexpr uint32_t TRIP_END_IDLE_MS    = 900000UL;    // 15 minutes

struct TripEnd {
  uint32_t lastMoveMs = 0;      // last time the car was moving
  uint32_t keyOffSinceMs = 0;   // when the key went off (valid while keyOff is true)
  bool     keyOff = false;
};

// True while the car should count as moving. No GPS fix is "unknown": with the key on it counts as moving
// (a dropout while driving must not end the trip); with the key off it does not (a car parked in a garage
// has no fix, and must still end).
bool tripIsMoving(bool fixGood, float speedMph, bool keyOff, float thresholdMph = TRIP_END_MOVING_MPH);

// Call when a trip file opens.
void tripEndStart(TripEnd& t, uint32_t nowMs, bool keyOff);

// Call once per GPS record while a trip file is open. Returns true when the trip is over.
// Safe across millis() wraparound.
bool tripEndUpdate(TripEnd& t, uint32_t nowMs, bool moving, bool keyOff);
