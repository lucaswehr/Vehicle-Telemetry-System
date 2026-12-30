// The car firmware: GPS + SD logging + OBD-II (Bluetooth) + the screen, all at once.
//   pio run -e car -t upload && pio device monitor
// The ELM327 runs in its own task (src/elm327.cpp); everything else stays in this loop, so the GPS and
// logging code is the same as the baseline build (main.cpp, the "esp32dev" environment).
#include <Arduino.h>
#include <string.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>
#include "gps.h"
#include "logger.h"
#include "metrics.h"
#include "elm327.h"
#include "dtc_fake.h"
#include "display_ui.h"
#include "dashmodel.h"
#include "places.h"
#include "tripname.h"

static const int LOCAL_STD_OFFSET_HOURS = -8;    // Pacific Standard Time; US daylight saving is added automatically

// Task watchdog: if loop() does not come back around within this long, the chip resets itself. Normal passes
// take well under a second (worst seen: 185 ms), so 10 s only ever fires on a real hang. The reset reason is
// recorded in the next trip file (loggerSetBootReason), where it shows up as "task watchdog".
static const uint32_t WDT_TIMEOUT_S = 10;

static void watchdogStart() {
#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = WDT_TIMEOUT_S * 1000;
  cfg.idle_core_mask = 0;                      // watch only loop(), not the idle tasks
  cfg.trigger_panic = true;                    // reset instead of just printing a warning
  esp_err_t e = esp_task_wdt_reconfigure(&cfg);
  if (e != ESP_OK) e = esp_task_wdt_init(&cfg);
#else
  esp_err_t e = esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif
  if (e == ESP_OK) e = esp_task_wdt_add(NULL);  // NULL = this task (the Arduino loop task)
  Serial.printf("watchdog: %s (%lu s)\n", e == ESP_OK ? "on" : "FAILED to start", (unsigned long)WDT_TIMEOUT_S);
}

static DashInput dash;
static GpsFix lastFix;

static const char* sdLabel(SdState st) {
  switch (st) {
    case SdState::ARMED:     return "READY";
    case SdState::LOGGING:   return "LOGGING";
    case SdState::UNMOUNTED: return "DOWN";
    case SdState::FULL:      return "FULL";
  }
  return "?";
}

static const char* elmLabel(ElmLink l) {
  switch (l) {
    case ElmLink::OFF:        return "OFF";
    case ElmLink::CONNECTING: return "CONNECTING";
    case ElmLink::LIVE:       return "LIVE";
    case ElmLink::KEY_OFF:    return "KEY OFF";
    case ElmLink::DOWN:       return "LOST";
  }
  return "?";
}

// Moves everything the screen shows into one DashInput.
static void updateDash(uint32_t now, GpsStatus gst) {
  ElmSnapshot s;
  elmGetSnapshot(s);
  dash.obdSpeedKmh = s.speedKmh;
  dash.rpm = s.rpm;
  dash.throttlePct = s.throttlePct;
  dash.loadPct = s.loadPct;
  dash.coolantC = s.coolantC;
  dash.volts = s.volts;
  dash.mafGps = s.mafGps;
  dash.elm = s.link;
  loggerSetKeyOff(s.link == ElmLink::KEY_OFF);         // lets the logger close the trip file once the car has parked

  ElmDtcState ds;                                      // check engine light and trouble codes
  elmGetDtcState(ds);
  dash.dtcLightKnown = ds.lightKnown;
  dash.dtcLightOn = ds.lightOn;
  dash.dtcCarCount = ds.carCount;
  dash.dtcLightAtMs = ds.lightAtMs;
  dash.dtcStoredKnown = ds.storedKnown;
  dash.dtcPendingKnown = ds.pendingKnown;
  dash.dtcStored = ds.stored;
  dash.dtcPending = ds.pending;

  dash.gps = gst;
  dash.sats = lastFix.sats;
  bool good = (gst == GpsStatus::OK) && lastFix.valid;
  if (good) {
    sampleSet(dash.gpsSpeedMph, lastFix.speedMph, now);
    sampleSet(dash.lat, (float)lastFix.lat, now);
    sampleSet(dash.lon, (float)lastFix.lon, now);
    sampleSet(dash.altM, lastFix.altM, now);
    sampleSet(dash.headingDeg, lastFix.headingDeg, now);

    // Local date and clock from the GPS time (the screen keeps it running between updates).
    int off = LOCAL_STD_OFFSET_HOURS + (usDstActive(lastFix.utcDate, lastFix.utcTime, LOCAL_STD_OFFSET_HOURS) ? 1 : 0);
    LocalClock lc;
    if (utcToLocalClock(lastFix.utcDate, lastFix.utcTime, off, lc))
      dashClockSet(dash.clock, lc.month, lc.day, lc.hour, lc.minute, lc.second, now);
  }

  dash.sd = loggerState();
  dash.sdFreeKnown = (dash.sd != SdState::UNMOUNTED);
  dash.sdFreeMb = loggerFreeMb();
  dashTripLabel(loggerPath(), dash.sdFile, sizeof dash.sdFile);
  dash.sdTripEnded = loggerTripEnded();

  float mph = 0;
  bool speedOk = dashSpeedMph(dash, now, mph);
  if (speedOk) tripUpdate(dash.trip, mph, now);
  fuelUpdate(dash.fuel, dash.trip.started, sampleFresh(dash.mafGps, now, DASH_OBD_MAX_AGE_MS), dash.mafGps.v, speedOk, mph, now);

  // The nearest town, once a second (it scans the whole table, which takes a moment).
  static uint32_t lastCity = 0;
  if (now - lastCity >= 1000) {
    lastCity = now;
    PlaceMatch m;
    if (good && placeNearest(PLACES, PLACES_COUNT, (float)lastFix.lat, (float)lastFix.lon, PLACE_MAX_KM, m)) {
      strncpy(dash.city, m.name, sizeof dash.city - 1);
      dash.city[sizeof dash.city - 1] = '\0';
      strncpy(dash.cityState, m.state, sizeof dash.cityState - 1);
      dash.cityState[sizeof dash.cityState - 1] = '\0';
      dash.cityKnown = true;
    } else {
      dash.cityKnown = false;
    }
  }
}

void setup() {
  Serial.begin(115200);
  uint8_t why = (uint8_t)esp_reset_reason();
  Serial.printf("boot: %s (reset reason %u)\n", bootReasonName(why), (unsigned)why);
  loggerSetBootReason(why);
  dash.bootKnown = true;                           // shown on the SYSTEM page
  dash.bootReason = why;
  gpsInit();
  loggerInit();          // a failure here is not fatal: loggerUpdate() keeps retrying
  displayInit();
  elmStart();
  watchdogStart();       // last, so slow start-up work (SD mount, display init) cannot trip it
}

void loop() {
  // "Still alive": must happen at least every WDT_TIMEOUT_S. Not done while the SD task is hung (silent for 30 s), so a
  // hung card task ends in the same restart a hung loop() would get; a merely slow card never does this.
  if (loggerTaskAlive()) {
    esp_task_wdt_reset();
  } else {
    static bool said = false;
    if (!said) { said = true; Serial.println("SD task has not answered for 30 s: letting the watchdog restart the board"); }
  }
  // Loop period, measured the same way as in main.cpp so the two builds can be compared.
  static uint32_t prevStart = 0;
  static uint32_t printUs = 0;
  static Stat loopWin, loopAll, dispWin, gpsWin, logWin, dashWin;
  uint32_t start = micros();
  if (prevStart != 0) {
    uint32_t period = start - prevStart;
    period = (period > printUs) ? period - printUs : 0;
    statRecord(loopWin, period);
    statRecord(loopAll, period);
  }
  printUs = 0;
  prevStart = start;

  GpsFix fix;
  uint32_t g0 = micros();
  gpsPoll(fix);
  lastFix = fix;
  GpsStatus gst = gpsGetStatus();
  statRecord(gpsWin, micros() - g0);
  uint32_t l0 = micros();
  loggerUpdate(fix, gst, gpsFixCount());
  statRecord(logWin, micros() - l0);

  ElmLogItem item;                                   // OBD readings waiting to be logged
  while (elmPopLog(item)) {
    ElmRecord e;
    e.pid = item.pid; e.status = item.status; e.nbytes = item.nbytes;
    memcpy(e.raw, item.raw, sizeof e.raw);
    loggerLogElm(e, item.tMs);                         // logged once a trip is open; it never decides when a trip starts
  }

  ElmDtcItem dtcItem;                                  // trouble-code reports (trip start, and when they change)
  while (elmPopDtc(dtcItem)) {
    DtcRecord d;
    d.mode = dtcItem.rep.mode;
    d.light = dtcItem.rep.light;
    d.count = dtcItem.rep.list.count;
    for (uint8_t i = 0; i < d.count; i++) d.code[i] = dtcItem.rep.list.code[i];
    loggerLogDtc(d, dtcItem.tMs);
  }

  static uint8_t lastFake = 0;                         // when the bench switch goes off, forget what it made up
  uint8_t fakeNow = elmFakeScenario();
  if (lastFake && !fakeNow) loggerForgetCodes();
  lastFake = fakeNow;

  ElmFreezeItem freezeItem;                            // freeze frame for a stored code (logging only)
  while (elmPopFreeze(freezeItem)) loggerLogFreeze(freezeItem.rec, freezeItem.tMs);

  static bool probeHandedOver = false;                 // the car's supported-PID answers, once the probe is done
  if (!probeHandedOver && elmProbeCount() > 0) {
    ElmRecord pr[4];
    uint32_t pt[4];
    uint8_t n = 0;
    ElmLogItem pi;
    for (uint8_t i = 0; i < 4 && elmProbeGet(i, pi); i++) {
      pr[n].pid = pi.pid; pr[n].status = pi.status; pr[n].nbytes = pi.nbytes;
      memcpy(pr[n].raw, pi.raw, sizeof pr[n].raw);
      pt[n++] = pi.tMs;
    }
    loggerSetProbe(pr, pt, n);
    probeHandedOver = true;
  }

  uint32_t now = millis();
  uint32_t u0 = micros();
  updateDash(now, gst);
  statRecord(dashWin, micros() - u0);
  uint32_t d0 = micros();
  displayTick(dash, now);
  statRecord(dispWin, micros() - d0);
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == 'n') displayNextPage();
    else if (c == 't') displayToggleTouch();
    else if (c == 'f') {                             // bench test only: pretend the car has a check engine light and codes
      uint8_t s = elmFakeNext();
      if (s) Serial.printf("fake codes %u of %u: %s\n  (real OBD polling is paused; a trip file opened now will contain these fake codes)\n",
                           (unsigned)s, (unsigned)DTCFAKE_SCENARIOS, dtcFakeName(s));
      else   Serial.println("fake codes OFF: back to the real car");
    }
    else if (c == 'h') {                             // bench test only: hang on purpose to prove the watchdog resets us
      Serial.println("hanging on purpose; expect a reset in about 10 s");
      while (true) {}
    }
  }

  static uint32_t last = 0;
  if (now - last >= 1000) {
    last = now;
    uint32_t p0 = micros();
    Serial.printf("gps %s sats %u | sd %s free %lu MB | elm %s | records %lu dropped %lu errors %lu | elm queue drops %lu\n",
                  gst == GpsStatus::OK ? "FIX" : gst == GpsStatus::NO_FIX ? "NO FIX" : "LOST", (unsigned)lastFix.sats,
                  sdLabel(loggerState()), (unsigned long)loggerFreeMb(), elmLabel(dash.elm),
                  (unsigned long)loggerRecords(), (unsigned long)loggerDropped(), (unsigned long)loggerWriteErrors(),
                  (unsigned long)elmQueueDrops());
    Stat fw = loggerFlushTakeWindow();
    const Stat& fa = loggerFlushTotal();
    Serial.printf("perf loop us avg %lu max %lu (all-time max %lu) | flush n=%lu avg %lu max %lu (all-time max %lu)\n",
                  (unsigned long)statAvg(loopWin), (unsigned long)loopWin.maxV, (unsigned long)loopAll.maxV,
                  (unsigned long)fw.count, (unsigned long)statAvg(fw), (unsigned long)fw.maxV, (unsigned long)fa.maxV);

    HealthRecord h;                                    // the same numbers, saved into the trip file
    h.maxLoopUs = loopWin.maxV;
    h.maxFlushUs = fw.maxV;
    h.maxDisplayUs = dispWin.maxV;
    h.dropped = loggerDropped();
    h.queueDrops = elmQueueDrops();
    h.freeHeap = ESP.getFreeHeap();
    loggerLogHealth(h, now);

    PerfRecord pf;                                     // where the time goes, and how close the limits are
    pf.maxGpsUs = gpsWin.maxV;
    pf.maxLoggerUs = logWin.maxV;
    pf.maxDashUs = dashWin.maxV;
    pf.gpsRxPeak = gpsRxPeakTake();
    pf.loopStackFree = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    pf.elmStackFree = elmStackFreeBytes();
    loggerLogPerf(pf, now);
    Serial.printf("perf parts us max: gps %lu logger %lu dash %lu display %lu | gps rx peak %lu/%lu B | sd queue peak %lu/%lu B | stack free: loop %lu elm %lu sd %lu B\n",
                  (unsigned long)pf.maxGpsUs, (unsigned long)pf.maxLoggerUs, (unsigned long)pf.maxDashUs,
                  (unsigned long)dispWin.maxV, (unsigned long)pf.gpsRxPeak, (unsigned long)GPS_RX_BUFFER_BYTES,
                  (unsigned long)loggerQueuePeakTake(), (unsigned long)loggerQueueBytes(),
                  (unsigned long)pf.loopStackFree, (unsigned long)pf.elmStackFree, (unsigned long)loggerTaskStackFree());
    statReset(gpsWin);
    statReset(logWin);
    statReset(dashWin);
    statReset(loopWin);
    statReset(dispWin);
    printUs = micros() - p0;
  }
}
