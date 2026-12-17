#include "dtc_watch.h"

// Wrap-safe "has this time been reached" (millis() wraps after about 49 days).
static bool reached(uint32_t now, uint32_t at) { return (int32_t)(now - at) >= 0; }

static bool sameCodes(const DtcList& a, const DtcList& b) {
  if (a.count != b.count) return false;
  for (uint8_t i = 0; i < a.count; i++) {        // the car may list the same codes in a different order
    bool found = false;
    for (uint8_t j = 0; j < b.count && !found; j++) found = (a.code[i] == b.code[j]);
    if (!found) return false;
  }
  return true;
}

static void wantRead(DtcKind& k, uint32_t now) {
  k.want = true;
  k.fails = 0;
  k.retryAtMs = now;
}

uint8_t dtcWatchLight(const DtcWatch& w) {
  if (!w.haveLight) return DTC_LIGHT_UNKNOWN;
  return w.lightOn ? DTC_LIGHT_ON : DTC_LIGHT_OFF;
}

void dtcWatchStart(DtcWatch& w, uint32_t now) {
  w = DtcWatch();
  w.lightAtMs = now;                              // the light first, so the first reports carry its state
  w.rereadAtMs = now + DTCW_REREAD_EVERY_MS;
  wantRead(w.stored, now);
  wantRead(w.pending, now);
}

DtcAsk dtcWatchNext(DtcWatch& w, uint32_t now) {
  if (reached(now, w.rereadAtMs)) {               // pending codes can change while the light and the count stay put
    wantRead(w.stored, now);
    wantRead(w.pending, now);
    w.rereadAtMs = now + DTCW_REREAD_EVERY_MS;
  }
  if (reached(now, w.lightAtMs)) return DtcAsk::LIGHT;
  if (w.stored.want  && reached(now, w.stored.retryAtMs))  return DtcAsk::STORED;
  if (w.pending.want && reached(now, w.pending.retryAtMs)) return DtcAsk::PENDING;
  return DtcAsk::NOTHING;
}

void dtcWatchOnLight(DtcWatch& w, ElmStatus status, bool lightOn, uint8_t carCount, uint32_t now) {
  w.lightAtMs = now + DTCW_LIGHT_EVERY_MS;
  if (status != ElmStatus::OK) return;            // keep what we knew; try again at the next check
  bool changed = !w.haveLight || lightOn != w.lightOn || carCount != w.carCount;
  w.haveLight = true;
  w.lightOn = lightOn;
  w.carCount = carCount;
  if (changed) {                                  // something moved: read both lists now
    wantRead(w.stored, now);
    wantRead(w.pending, now);
    w.rereadAtMs = now + DTCW_REREAD_EVERY_MS;
  }
}

bool dtcWatchOnCodes(DtcWatch& w, uint8_t mode, ElmStatus status, const DtcList& list, uint32_t now, DtcReport& out) {
  DtcKind* k = nullptr;
  if (mode == DTC_MODE_STORED)       k = &w.stored;
  else if (mode == DTC_MODE_PENDING) k = &w.pending;
  else return false;

  if (status != ElmStatus::OK) {                  // no answer is not "no codes": report nothing
    if (++k->fails >= DTCW_MAX_FAILS) k->want = false;      // give up until the light or count moves, or the next re-read
    else k->retryAtMs = now + DTCW_RETRY_MS;
    return false;
  }

  k->fails = 0;
  k->want = false;
  k->have = true;
  k->list = list;

  uint8_t light = dtcWatchLight(w);
  bool report = !k->emitted || k->emittedLight != light || !sameCodes(k->emittedList, list);
  if (!report) return false;

  k->emitted = true;
  k->emittedLight = light;
  k->emittedList = list;
  out.mode = mode;
  out.light = light;
  out.list = list;
  return true;
}
