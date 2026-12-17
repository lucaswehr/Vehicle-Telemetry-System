#pragma once
#include <stdint.h>
#include "dashmodel.h"      // Sample, ElmLink
#include "dtc_watch.h"     // DtcReport, DtcList

// Hardware layer for the ELM327 Bluetooth Classic adapter. It runs in its own FreeRTOS task, so the
// slow parts (finding the adapter, connecting, waiting for replies) never stall GPS, SD logging or the
// screen. The task asks the car what lib/elm_poll tells it to; this file only moves text in and out.

// The latest readings, each with the time it arrived (millis). Copy it out with elmGetSnapshot().
struct ElmSnapshot {
  Sample  rpm, speedKmh, throttlePct, loadPct, coolantC, volts, mafGps;
  ElmLink link = ElmLink::OFF;
};

// One reading that should go into the log (already filtered by the poller's logging policy).
struct ElmLogItem {
  uint32_t tMs;
  uint8_t  pid;          // mode 01 PID, or 0xF0 for the adapter voltage
  uint8_t  status;       // 0 OK, 1 NO DATA, 2 error (same codes as the log format)
  uint8_t  nbytes;       // data bytes in raw (0 unless OK)
  uint8_t  raw[4];       // as the car sent them; the voltage is millivolts, big-endian
};

// A trouble-code report the logger should write (the light and code lists changed, or the trip began).
struct ElmDtcItem {
  uint32_t  tMs;
  DtcReport rep;
};

// A freeze frame (what the engine was doing when a stored code was set) that the logger should write.
struct ElmFreezeItem {
  uint32_t     tMs;
  FreezeRecord rec;
};

// What the car last said about the check engine light and its codes, for the screen. Nothing is shown as
// "none" until the car has actually answered: the *Known flags stay false after a failed or missing answer.
struct ElmDtcState {
  bool     lightKnown = false;
  bool     lightOn = false;
  uint8_t  carCount = 0;          // the car's own count of stored codes (PID 01 01)
  bool     storedKnown = false;
  bool     pendingKnown = false;
  DtcList  stored;
  DtcList  pending;
  uint32_t lightAtMs = 0;         // when the light was last read (millis)
};

void     elmStart();                          // creates the task; call once from setup()
void     elmGetSnapshot(ElmSnapshot& out);    // thread-safe copy
bool     elmPopLog(ElmLogItem& out);          // next reading for the log; false when none are waiting
// Bench testing only: pretend the car reports a check engine light, trouble codes and a freeze frame, using the canned
// replies in lib/dtc_fake. The replies go through the real parsers, queues, logger and screen. Each call moves to the
// next scenario (1..DTCFAKE_SCENARIOS) and then back to 0 = off (the real car). While it is on, real OBD polling is
// paused. Returns the scenario now selected.
uint8_t  elmFakeNext();
uint8_t  elmFakeScenario();
bool     elmPopFreeze(ElmFreezeItem& out);    // next freeze frame for the log; false when none are waiting
bool     elmPopDtc(ElmDtcItem& out);          // next code report for the log; false when none are waiting
void     elmGetDtcState(ElmDtcState& out);    // thread-safe copy
uint32_t elmQueueDrops();
uint32_t elmStackFreeBytes();                 // least free stack the OBD task has had, in bytes (0 if not started)

// The car's answers to "which PIDs do you support" (PIDs 00/20/40/60), kept from the first successful probe.
// Count is 0 until the probe has finished; then get(i) fills `out` for i < count.
uint8_t elmProbeCount();
bool    elmProbeGet(uint8_t i, ElmLogItem& out);                     // readings lost because the log queue was full
