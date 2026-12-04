#pragma once
#include <stdint.h>

// Fuel use and miles per gallon, worked out from the car's mass air flow (MAF) reading. No hardware calls,
// so it is unit-tested on the PC.
//
// How: the engine computer holds the air-to-fuel ratio at about 14.7 : 1 (grams of air per gram of petrol),
// so grams of fuel per second = MAF / 14.7, and a US gallon of petrol weighs about 2,834 g.
//   gallons per hour = MAF (g/s) x 3600 / 14.7 / 2834  =  MAF x 0.0864
//   miles per gallon = speed (mph) / gallons per hour  =  speed x 11.57 / MAF
// It is an estimate: the computer runs richer than 14.7 : 1 when cold or under hard acceleration, so real fuel
// use is a little higher. Fill the tank, drive, refill, and set FUEL_CAL below to (real gallons / this total).

constexpr float FUEL_AIR_FUEL_RATIO = 14.7f;
constexpr float FUEL_GRAMS_PER_GAL  = 2834.0f;
constexpr float FUEL_CAL            = 1.0f;       // multiplies every fuel figure; the one number to calibrate
constexpr float FUEL_MAF_MIN_GPS    = 0.3f;       // below this the reading is treated as no airflow data
constexpr uint32_t FUEL_MAX_GAP_MS  = 2000;       // a longer pause between updates is skipped, not integrated
constexpr float FUEL_MPG_MAX        = 99.9f;      // instant mpg is capped here (coasting with a closed throttle reads huge)
constexpr float FUEL_MIN_MILES      = 0.1f;       // trip average is not shown before this distance

// Gallons per hour for an airflow in g/s.
float fuelGalPerHour(float mafGps, float cal = FUEL_CAL);

// Miles per gallon right now. False when airflow or speed is unusable. Capped at FUEL_MPG_MAX.
// At a standstill (speed below minMph) there is no mpg, only a fuel rate: returns false.
bool fuelInstantMpg(float mph, float mafGps, float& mpg, float minMph = 3.0f, float cal = FUEL_CAL);

struct FuelStats {
  double   gallons = 0;       // fuel used so far
  double   miles = 0;         // distance covered over the same intervals
  bool     haveLast = false;
  uint32_t lastMs = 0;
};

// Call every screen update. An interval counts only when BOTH airflow and speed are known, so the fuel and the
// distance always cover the same stretch of road (otherwise the average would drift). `active` is false until
// the trip has started.
void fuelUpdate(FuelStats& s, bool active, bool mafOk, float mafGps, bool speedOk, float mph, uint32_t nowMs, float cal = FUEL_CAL);

// Trip average. False until FUEL_MIN_MILES have been covered and some fuel has been used.
bool fuelAverageMpg(const FuelStats& s, float& mpg);

void fuelReset(FuelStats& s);
