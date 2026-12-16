#pragma once
#include <stdint.h>
#include "elm_parse.h"
#include "dtc.h"
#include "logfmt.h"     // DTC_LIGHT_*

// Pure logic that decides WHEN to ask the car about the check engine light and trouble codes, and WHEN what it
// said is worth logging. No Bluetooth or Arduino calls, so it runs in native tests. The ELM task loops:
//     DtcAsk a = dtcWatchNext(w, now);
//     if (a != DtcAsk::NOTHING) { send the request; wait for the reply; report it with dtcWatchOnLight() or
//                                 dtcWatchOnCodes(); if that returns true, queue the report for the logger; }
//
// What it asks, and when:
//   - the light (PID 01 01) every 10 seconds: one cheap request that shows whether anything changed;
//   - the stored (mode 03) and pending (mode 07) codes at the start, and again whenever the light or the car's own
//     count of stored codes changes;
//   - both lists again every 60 seconds regardless, because pending codes can appear without the light or the
//     count moving.
// What it reports (a DtcReport per kind): the first successful read after a start, and any later read where the
// codes or the light differ from what was last reported. A read that fails (no answer, bus error) reports
// nothing and is retried a few times, so "the car did not answer" can never be logged as "no codes".

constexpr uint32_t DTCW_LIGHT_EVERY_MS  = 10000;
constexpr uint32_t DTCW_REREAD_EVERY_MS = 60000;
constexpr uint32_t DTCW_RETRY_MS        = 5000;    // after a failed read
constexpr uint8_t  DTCW_MAX_FAILS       = 3;       // failed reads in a row before giving up until the next change

enum class DtcAsk : uint8_t { NOTHING = 0, LIGHT, STORED, PENDING };

// A code report that should be logged.
struct DtcReport {
  uint8_t mode;       // DTC_MODE_STORED or DTC_MODE_PENDING
  uint8_t light;      // DTC_LIGHT_ON / OFF / UNKNOWN at the time of the read
  DtcList list;
};

struct DtcKind {
  bool     want = false;        // a read is wanted
  uint8_t  fails = 0;           // failed reads in a row
  uint32_t retryAtMs = 0;       // do not ask before this time
  bool     emitted = false;     // something has been reported for this kind since the last start
  uint8_t  emittedLight = 0;
  DtcList  emittedList;
  bool     have = false;        // a successful read exists
  DtcList  list;                // the latest successful read
};

struct DtcWatch {
  uint32_t lightAtMs = 0;       // next light check
  uint32_t rereadAtMs = 0;      // next full re-read
  bool     haveLight = false;   // the car has answered PID 01 at least once since the start
  bool     lightOn = false;
  uint8_t  carCount = 0;        // the car's own count of stored codes (PID 01)
  DtcKind  stored;
  DtcKind  pending;
};

// The key came on or the link came back: forget what was reported and ask everything now.
void dtcWatchStart(DtcWatch& w, uint32_t nowMs);

// What to ask right now, if anything. Call dtcWatchOnLight / dtcWatchOnCodes with the outcome before calling again.
DtcAsk dtcWatchNext(DtcWatch& w, uint32_t nowMs);

// Outcome of the light request. On any status but OK the previous knowledge is kept and the next check is 10 s out.
void dtcWatchOnLight(DtcWatch& w, ElmStatus status, bool lightOn, uint8_t carCount, uint32_t nowMs);

// Outcome of a codes request (mode 03 or 07). Returns true and fills `out` when the result should be logged.
bool dtcWatchOnCodes(DtcWatch& w, uint8_t mode, ElmStatus status, const DtcList& list, uint32_t nowMs, DtcReport& out);

// The light as the log stores it: DTC_LIGHT_UNKNOWN until the car has answered.
uint8_t dtcWatchLight(const DtcWatch& w);
