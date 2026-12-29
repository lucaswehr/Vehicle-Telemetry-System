#include "dashmodel.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

// ---------- samples ----------
void sampleSet(Sample& s, float v, uint32_t nowMs) { s.v = v; s.atMs = nowMs; s.have = true; }

bool sampleFresh(const Sample& s, uint32_t nowMs, uint32_t maxAgeMs) {
  return s.have && (uint32_t)(nowMs - s.atMs) <= maxAgeMs;
}

// ---------- trip ----------
void tripReset(TripStats& t) { t = TripStats(); }

void tripUpdate(TripStats& t, float mph, uint32_t nowMs) {
  if (mph < 0) mph = 0;
  bool justStarted = false;
  if (!t.started && mph >= DASH_TRIP_START_MPH) {
    t.started = true;
    t.startMs = nowMs;
    justStarted = true;                           // the time before this tick was spent below the start speed
  }
  if (t.started) {
    if (t.haveLast && !justStarted) {
      uint32_t dt = nowMs - t.lastMs;
      if (dt <= 2000) t.miles += mph * (float)dt / 3600000.0f;
    }
    if (mph > t.topMph) t.topMph = mph;
  }
  t.lastMs = nowMs;
  t.haveLast = true;
}

// ---------- conversions and levels ----------
float cToF(float c) { return c * 9.0f / 5.0f + 32.0f; }
float mToFt(float m) { return m * 3.28084f; }

Level levelCoolantF(float f) {
  if (f >= DASH_COOLANT_BAD_F) return Level::BAD;
  if (f >= DASH_COOLANT_WARN_F) return Level::WARN;
  return Level::OK;
}

Level levelRpm(float rpm) {
  if (rpm >= DASH_RPM_BAD) return Level::BAD;
  if (rpm >= DASH_RPM_WARN) return Level::WARN;
  return Level::OK;
}

Level levelVoltage(float v, bool running) {
  if (running) {
    if (v < DASH_VOLT_RUN_BAD) return Level::BAD;
    if (v < DASH_VOLT_RUN_WARN || v > DASH_VOLT_RUN_HIGH) return Level::WARN;
    return Level::OK;
  }
  if (v < DASH_VOLT_OFF_BAD) return Level::BAD;
  if (v < DASH_VOLT_OFF_WARN) return Level::WARN;
  return Level::OK;
}

Level levelSats(uint8_t sats) {
  if (sats >= DASH_SATS_OK) return Level::OK;
  if (sats >= DASH_SATS_WARN) return Level::WARN;
  return Level::BAD;
}

const char* compassPoint(float deg) {
  static const char* const names[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  float d = fmodf(deg, 360.0f);
  if (d < 0) d += 360.0f;
  int idx = (int)((d + 22.5f) / 45.0f) % 8;
  return names[idx];
}

// ---------- source selection ----------
bool dashEngineRunning(const DashInput& in, uint32_t nowMs) {
  return sampleFresh(in.rpm, nowMs, DASH_OBD_MAX_AGE_MS) && in.rpm.v > DASH_ENGINE_RUNNING_RPM;
}

bool dashSpeedMph(const DashInput& in, uint32_t nowMs, float& mph) {
  if (sampleFresh(in.obdSpeedKmh, nowMs, DASH_OBD_MAX_AGE_MS)) {
    mph = in.obdSpeedKmh.v * 0.621371f;          // the car's own speed works below 5 mph, where GPS is noisy
    return true;
  }
  if (in.gps == GpsStatus::OK && sampleFresh(in.gpsSpeedMph, nowMs, DASH_GPS_MAX_AGE_MS)) {
    mph = in.gpsSpeedMph.v;
    return true;
  }
  return false;
}

// ---------- building fields ----------
static int rnd(float v) { return (int)(v + (v >= 0 ? 0.5f : -0.5f)); }

static void copyTo(char* dst, size_t cap, const char* src) {
  strncpy(dst, src, cap - 1);
  dst[cap - 1] = '\0';
}

static DashField* add(DashPage& p, const char* label, const char* unit) {
  DashField* f = &p.f[p.count++];
  copyTo(f->label, sizeof f->label, label);
  copyTo(f->unit, sizeof f->unit, unit);
  copyTo(f->value, sizeof f->value, "--");
  f->detail[0] = '\0';
  f->level = Level::NONE;
  return f;
}

static void setText(DashField* f, const char* text, Level lv) {
  copyTo(f->value, sizeof f->value, text);
  f->level = lv;
}

static void setInt(DashField* f, int v, Level lv) {
  snprintf(f->value, sizeof f->value, "%d", v);
  f->level = lv;
}

static void setDec(DashField* f, float v, int decimals, Level lv) {
  snprintf(f->value, sizeof f->value, "%.*f", decimals, (double)v);
  f->level = lv;
}

static bool gpsFresh(const DashInput& in, const Sample& s, uint32_t now) {
  return in.gps == GpsStatus::OK && sampleFresh(s, now, DASH_GPS_MAX_AGE_MS);
}

static void pageDrive(const DashInput& in, uint32_t now, DashPage& p) {
  p.title = "DRIVE";
  float mph;
  DashField* f = add(p, "SPEED", "mph");
  if (dashSpeedMph(in, now, mph)) setInt(f, rnd(mph), Level::OK);

  f = add(p, "RPM", "");
  if (sampleFresh(in.rpm, now, DASH_OBD_MAX_AGE_MS)) setInt(f, rnd(in.rpm.v), levelRpm(in.rpm.v));

  f = add(p, "THROTTLE", "%");
  if (sampleFresh(in.throttlePct, now, DASH_OBD_MAX_AGE_MS)) setInt(f, rnd(in.throttlePct.v), Level::OK);

  f = add(p, "ENGINE LOAD", "%");
  if (sampleFresh(in.loadPct, now, DASH_OBD_MAX_AGE_MS)) setInt(f, rnd(in.loadPct.v), Level::OK);

  f = add(p, "COOLANT", "F");
  if (sampleFresh(in.coolantC, now, DASH_OBD_MAX_AGE_MS * 5)) {   // slow group: refreshed about once a second
    float fh = cToF(in.coolantC.v);
    setInt(f, rnd(fh), levelCoolantF(fh));
  }

  f = add(p, "VOLTAGE", "V");
  if (sampleFresh(in.volts, now, DASH_VOLT_MAX_AGE_MS))
    setDec(f, in.volts.v, 1, levelVoltage(in.volts.v, dashEngineRunning(in, now)));
}

static void formatDeg(char* out, size_t cap, float deg, char pos, char neg) {
  char h = deg >= 0 ? pos : neg;
  snprintf(out, cap, "%.5f %c", (double)fabsf(deg), h);
}

static void pageLocation(const DashInput& in, uint32_t now, DashPage& p) {
  p.title = "LOCATION";
  DashField* f = add(p, "ALTITUDE", "ft");
  if (gpsFresh(in, in.altM, now)) setInt(f, rnd(mToFt(in.altM.v)), Level::OK);

  f = add(p, "LATITUDE", "");
  if (gpsFresh(in, in.lat, now)) { formatDeg(f->value, sizeof f->value, in.lat.v, 'N', 'S'); f->level = Level::OK; }

  f = add(p, "LONGITUDE", "");
  if (gpsFresh(in, in.lon, now)) { formatDeg(f->value, sizeof f->value, in.lon.v, 'E', 'W'); f->level = Level::OK; }

  f = add(p, "CITY", "");
  if (in.gps == GpsStatus::OK && in.cityKnown && in.city[0]) {
    setText(f, in.city, Level::OK);
    copyTo(f->unit, sizeof f->unit, in.cityState);          // "WA" appears small on the right of the row
  }

  f = add(p, "HEADING", "");
  if (gpsFresh(in, in.headingDeg, now)) {
    snprintf(f->value, sizeof f->value, "%d %s", rnd(in.headingDeg.v) % 360, compassPoint(in.headingDeg.v));
    f->level = Level::OK;
  }

  f = add(p, "TRIP", "mi");
  if (in.trip.started) setDec(f, in.trip.miles, 1, Level::OK);

  f = add(p, "TOP SPEED", "mph");
  if (in.trip.started) setInt(f, rnd(in.trip.topMph), Level::OK);

  f = add(p, "TRIP TIME", "");
  if (in.trip.started) {
    uint32_t s = (now - in.trip.startMs) / 1000;
    snprintf(f->value, sizeof f->value, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)((s / 60) % 60), (unsigned)(s % 60));
    f->level = Level::OK;
  }
}

static void pageFuel(const DashInput& in, uint32_t now, DashPage& p) {
  p.title = "FUEL";
  bool mafOk = sampleFresh(in.mafGps, now, DASH_OBD_MAX_AGE_MS);
  float mph = 0;
  bool speedOk = dashSpeedMph(in, now, mph);
  float v;

  DashField* f = add(p, "MPG NOW", "mpg");
  if (mafOk && speedOk && fuelInstantMpg(mph, in.mafGps.v, v)) {
    setDec(f, v, 1, Level::OK);
  } else if (mafOk && speedOk && mph < 3.0f) {
    setText(f, "IDLE", Level::INFO);                       // stopped: there is no miles-per-gallon, only a fuel rate
  }

  f = add(p, "TRIP AVG", "mpg");
  if (fuelAverageMpg(in.fuel, v)) setDec(f, v, 1, Level::OK);

  f = add(p, "FUEL USED", "gal");
  if (in.trip.started && in.fuel.haveLast) setDec(f, (float)in.fuel.gallons, 2, Level::OK);

  f = add(p, "FUEL RATE", "gal/h");
  if (mafOk) setDec(f, fuelGalPerHour(in.mafGps.v), 2, Level::OK);

  f = add(p, "AIRFLOW", "g/s");
  if (mafOk) setDec(f, in.mafGps.v, 1, Level::OK);
}

static bool dtcLightFresh(const DashInput& in, uint32_t now) {
  return in.dtcLightKnown && (uint32_t)(now - in.dtcLightAtMs) <= DASH_DTC_MAX_AGE_MS;
}

// Two rows for one list of codes: the first code (with its description) and the second. More than two shows
// "+N" at the right of the second row. A list the car has not answered shows "--", never "none".
static void codeRows(DashPage& p, const char* label, bool known, const DtcList& list, Level lv) {
  DashField* a = add(p, label, "");
  DashField* b = add(p, "", "");
  b->value[0] = '\0';
  if (!known) return;
  if (list.count == 0) { setText(a, "NONE", Level::OK); return; }
  DashField* row[2] = {a, b};
  for (uint8_t i = 0; i < 2 && i < list.count; i++) {
    dtcFormat(list.code[i], row[i]->value);
    row[i]->level = lv;
    const char* d = dtcDescribe(list.code[i]);
    if (d) copyTo(row[i]->detail, sizeof row[i]->detail, d);
  }
  if (list.count > 2) {
    snprintf(b->unit, sizeof b->unit, "+%u%s", (unsigned)(list.count - 2), list.overflow ? "+" : "");
  }
}

static void pageCodes(const DashInput& in, uint32_t now, DashPage& p) {
  p.title = "CODES";
  DashField* f = add(p, "CHECK LIGHT", "");
  if (dtcLightFresh(in, now)) setText(f, in.dtcLightOn ? "ON" : "OFF", in.dtcLightOn ? Level::BAD : Level::OK);
  codeRows(p, "STORED", in.dtcStoredKnown, in.dtcStored, Level::BAD);
  codeRows(p, "PENDING", in.dtcPendingKnown, in.dtcPending, Level::WARN);
}

const char* dashBootText(uint8_t reason, Level& level) {
  switch (reason) {
    case BOOT_POWERON:   level = Level::OK;   return "POWER-ON";
    case BOOT_EXTERNAL:  level = Level::INFO; return "RESET BUTTON";
    case BOOT_SOFTWARE:  level = Level::INFO; return "SOFTWARE";
    case BOOT_PANIC:     level = Level::BAD;  return "CRASH";
    case BOOT_INT_WDT:   level = Level::BAD;  return "INT WATCHDOG";
    case BOOT_TASK_WDT:  level = Level::BAD;  return "TASK WATCHDOG";
    case BOOT_WDT:       level = Level::BAD;  return "WATCHDOG";
    case BOOT_DEEPSLEEP: level = Level::INFO; return "DEEP SLEEP";
    case BOOT_BROWNOUT:  level = Level::BAD;  return "BROWNOUT";
    case BOOT_SDIO:      level = Level::INFO; return "SDIO RESET";
    default:             level = Level::INFO; return "UNKNOWN";
  }
}

void dashTripLabel(const char* path, char* out, size_t cap) {
  if (!cap) return;
  out[0] = '\0';
  if (!path) return;
  if (path[0] == '/') path++;
  // drop a leading "YYYY-" (four digits and a dash)
  if (path[0] >= '0' && path[0] <= '9' && path[1] >= '0' && path[1] <= '9' && path[2] >= '0' && path[2] <= '9' &&
      path[3] >= '0' && path[3] <= '9' && path[4] == '-')
    path += 5;
  size_t n = strlen(path);
  if (n >= 4 && strcmp(path + n - 4, ".bin") == 0) n -= 4;
  if (n >= cap) n = cap - 1;
  memcpy(out, path, n);
  out[n] = '\0';
}

static void pageSystem(const DashInput& in, uint32_t now, DashPage& p) {
  (void)now;
  p.title = "SYSTEM";
  DashField* f = add(p, "SD CARD", "");
  switch (in.sd) {
    case SdState::UNMOUNTED: setText(f, "DOWN", Level::BAD); break;
    case SdState::ARMED:     setText(f, "READY", Level::INFO); break;
    case SdState::LOGGING:   setText(f, "LOGGING", Level::OK); break;
    case SdState::FULL:      setText(f, "FULL", Level::BAD); break;
  }

  f = add(p, "TRIP FILE", "");                              // which file this drive is going into
  if (in.sd == SdState::LOGGING && in.sdFile[0]) setText(f, in.sdFile, Level::OK);
  else if (in.sd == SdState::ARMED && in.sdTripEnded) setText(f, "TRIP ENDED", Level::INFO);   // closed because the car parked

  f = add(p, "SD FREE", "");
  if (in.sd != SdState::UNMOUNTED && in.sdFreeKnown) {
    Level lv = in.sdFreeMb < DASH_SD_FREE_BAD_MB ? Level::BAD : in.sdFreeMb < DASH_SD_FREE_WARN_MB ? Level::WARN : Level::OK;
    if (in.sdFreeMb >= 1000) snprintf(f->value, sizeof f->value, "%.1f GB", (double)in.sdFreeMb / 1024.0);
    else snprintf(f->value, sizeof f->value, "%u MB", (unsigned)in.sdFreeMb);
    f->level = lv;
  }

  f = add(p, "ELM327", "");
  switch (in.elm) {
    case ElmLink::OFF:        setText(f, "OFF", Level::WARN); break;
    case ElmLink::CONNECTING: setText(f, "CONNECTING", Level::INFO); break;
    case ElmLink::LIVE:       setText(f, "LIVE", Level::OK); break;
    case ElmLink::KEY_OFF:    setText(f, "KEY OFF", Level::INFO); break;
    case ElmLink::DOWN:       setText(f, "LOST", Level::BAD); break;
  }

  f = add(p, "GPS", "");
  switch (in.gps) {
    case GpsStatus::OK:        setText(f, "FIX", Level::OK); break;
    case GpsStatus::NO_FIX:    setText(f, "NO FIX", Level::WARN); break;
    case GpsStatus::LINK_LOST: setText(f, "LOST", Level::BAD); break;
  }

  f = add(p, "SATELLITES", "");
  if (in.gps != GpsStatus::LINK_LOST) setInt(f, in.sats, levelSats(in.sats));

  f = add(p, "LAST BOOT", "");                              // why the board last restarted
  if (in.bootKnown) {
    Level lv;
    const char* t = dashBootText(in.bootReason, lv);
    setText(f, t, lv);
  }
}

void dashBuild(const DashInput& in, uint32_t nowMs, uint8_t page, DashPage& out) {
  out.count = 0;
  out.title = "";
  switch (page) {
    case 0:  pageDrive(in, nowMs, out); break;
    case 1:  pageLocation(in, nowMs, out); break;
    case 3:  pageFuel(in, nowMs, out); break;
    case 4:  pageCodes(in, nowMs, out); break;
    default: pageSystem(in, nowMs, out); break;
  }
}

// ---------- local clock, header date, footer ----------
void dashClockSet(DashClock& c, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute, uint8_t second, uint32_t nowMs) {
  c.have = true;
  c.month = month;
  c.day = day;
  c.secOfDay = (uint32_t)hour * 3600u + (uint32_t)minute * 60u + second;
  c.atMs = nowMs;
}

bool dashClockNow(const DashClock& c, uint32_t nowMs, uint8_t& hour, uint8_t& minute) {
  if (!c.have) return false;
  uint32_t age = nowMs - c.atMs;                     // wrap-safe
  if (age > DASH_CLOCK_MAX_AGE_MS) return false;
  uint32_t sod = (c.secOfDay + age / 1000u) % 86400u;
  hour = (uint8_t)(sod / 3600u);
  minute = (uint8_t)((sod / 60u) % 60u);
  return true;
}

bool dashDateText(const DashInput& in, uint32_t nowMs, char* out, size_t cap) {
  static const char* const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  uint8_t h, m;
  if (!dashClockNow(in.clock, nowMs, h, m) || in.clock.month < 1 || in.clock.month > 12 || in.clock.day < 1) {
    copyTo(out, cap, "--");
    return false;
  }
  snprintf(out, cap, "%s %u", months[in.clock.month - 1], (unsigned)in.clock.day);
  return true;
}

bool dashClockText(const DashInput& in, uint32_t nowMs, char* out, size_t cap) {
  uint8_t h, m;
  if (!dashClockNow(in.clock, nowMs, h, m)) {
    copyTo(out, cap, "--:--");
    return false;
  }
  unsigned h12 = h % 12 == 0 ? 12 : h % 12;
  snprintf(out, cap, "%u:%02u %s", h12, (unsigned)m, h < 12 ? "AM" : "PM");
  return true;
}

void dashFooter(const DashInput& in, uint32_t nowMs, DashFooter& out) {
  FooterItem* it = &out.item[0];
  switch (in.sd) {                                   // 0: is it recording
    case SdState::LOGGING:   copyTo(it->text, sizeof it->text, "REC");     it->level = Level::OK;   break;
    case SdState::ARMED:     copyTo(it->text, sizeof it->text, "READY");   it->level = Level::INFO; break;
    case SdState::FULL:      copyTo(it->text, sizeof it->text, "SD FULL"); it->level = Level::BAD;  break;
    default:                 copyTo(it->text, sizeof it->text, "NO SD");   it->level = Level::BAD;  break;
  }
  it = &out.item[1];                                 // 1: OBD link
  switch (in.elm) {
    case ElmLink::LIVE:       copyTo(it->text, sizeof it->text, "OBD");      it->level = Level::OK;   break;
    case ElmLink::KEY_OFF:    copyTo(it->text, sizeof it->text, "KEY OFF");  it->level = Level::INFO; break;
    case ElmLink::CONNECTING: copyTo(it->text, sizeof it->text, "OBD...");   it->level = Level::INFO; break;
    case ElmLink::DOWN:       copyTo(it->text, sizeof it->text, "OBD LOST"); it->level = Level::BAD;  break;
    default:                  copyTo(it->text, sizeof it->text, "OBD OFF");  it->level = Level::WARN; break;
  }
  it = &out.item[2];                                 // 2: GPS
  switch (in.gps) {
    case GpsStatus::OK:
      snprintf(it->text, sizeof it->text, "GPS %u", (unsigned)(in.sats > 99 ? 99 : in.sats));
      it->level = levelSats(in.sats);
      break;
    case GpsStatus::NO_FIX:   copyTo(it->text, sizeof it->text, "NO FIX");   it->level = Level::WARN; break;
    default:                  copyTo(it->text, sizeof it->text, "GPS LOST"); it->level = Level::BAD;  break;
  }
  it = &out.item[3];                                 // 3: clock
  it->level = dashClockText(in, nowMs, it->text, sizeof it->text) ? Level::OK : Level::NONE;
  it = &out.item[DASH_FOOTER_CEL];                   // 4: the check engine light; only drawn while it is on
  if (dtcLightFresh(in, nowMs) && in.dtcLightOn) { copyTo(it->text, sizeof it->text, "CEL"); it->level = Level::BAD; }
  else                                           { it->text[0] = '\0'; it->level = Level::NONE; }
}
