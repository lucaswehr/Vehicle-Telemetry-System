#include "fuelcalc.h"

static const float SECONDS_PER_HOUR = 3600.0f;

float fuelGalPerHour(float mafGps, float cal) {
  if (!(mafGps > 0.0f)) return 0.0f;
  return mafGps * SECONDS_PER_HOUR / FUEL_AIR_FUEL_RATIO / FUEL_GRAMS_PER_GAL * cal;
}

bool fuelInstantMpg(float mph, float mafGps, float& mpg, float minMph, float cal) {
  if (!(mafGps >= FUEL_MAF_MIN_GPS) || !(mph >= minMph)) return false;
  float gph = fuelGalPerHour(mafGps, cal);
  if (!(gph > 0.0f)) return false;
  float v = mph / gph;
  mpg = v > FUEL_MPG_MAX ? FUEL_MPG_MAX : v;
  return true;
}

void fuelReset(FuelStats& s) { s = FuelStats(); }

void fuelUpdate(FuelStats& s, bool active, bool mafOk, float mafGps, bool speedOk, float mph, uint32_t nowMs, float cal) {
  if (active && s.haveLast && mafOk && speedOk && mafGps >= 0.0f && mph >= 0.0f) {
    uint32_t dt = nowMs - s.lastMs;
    if (dt <= FUEL_MAX_GAP_MS) {
      s.gallons += (double)fuelGalPerHour(mafGps, cal) * (double)dt / 3600000.0;
      s.miles += (double)mph * (double)dt / 3600000.0;
    }
  }
  s.lastMs = nowMs;
  s.haveLast = true;
}

bool fuelAverageMpg(const FuelStats& s, float& mpg) {
  if (s.miles < FUEL_MIN_MILES || !(s.gallons > 0.0)) return false;
  mpg = (float)(s.miles / s.gallons);
  return true;
}
