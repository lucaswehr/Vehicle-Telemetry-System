#include "freeze.h"

static const uint8_t PIDS[FREEZE_MAX_ITEMS] = {
  FREEZE_PID_FUEL_SYS,        // 03 fuel system status (open or closed loop)
  PID_ENGINE_LOAD_PCT,        // 04
  PID_COOLANT_C,              // 05
  PID_FUEL_TRIM_ST_PCT,       // 06
  PID_FUEL_TRIM_LT_PCT,       // 07
  PID_MAP_KPA,                // 0B
  PID_RPM,                    // 0C
  PID_SPEED_KMH,              // 0D
  PID_INTAKE_C,               // 0F
  PID_THROTTLE_PCT            // 11
};

const uint8_t* freezePids(size_t& count) { count = FREEZE_MAX_ITEMS; return PIDS; }

uint8_t freezeDataBytes(uint8_t pid) {
  if (pid == FREEZE_PID_DTC || pid == FREEZE_PID_FUEL_SYS) return 2;
  for (uint8_t i = 0; i < FREEZE_MAX_ITEMS; i++)
    if (PIDS[i] == pid) return elmPidDataBytes(pid);
  return 0;
}

bool freezeRequest(uint8_t pid, char* out, size_t cap) {
  if (!out || cap < 7 || freezeDataBytes(pid) == 0) return false;
  const char* hx = "0123456789ABCDEF";
  out[0] = '0'; out[1] = '2'; out[2] = hx[pid >> 4]; out[3] = hx[pid & 15]; out[4] = '0'; out[5] = '0'; out[6] = '\0';
  return true;
}

ElmStatus freezeParse(const char* raw, uint8_t pid, uint8_t* out, uint8_t& n) {
  uint8_t need = freezeDataBytes(pid);
  if (need == 0 || !out) return ElmStatus::UNSUPPORTED_PID;
  uint8_t d[4];
  ElmStatus s = elmParseModeData(raw, 0x02, pid, true, need, d);
  if (s == ElmStatus::OK) {
    for (uint8_t i = 0; i < need; i++) out[i] = d[i];
    n = need;
  }
  return s;
}

void freezeBegin(FreezeRecord& f) { f = FreezeRecord(); f.code = 0; f.count = 0; }

void freezeSetCode(FreezeRecord& f, const uint8_t* d) { f.code = (uint16_t)((d[0] << 8) | d[1]); }

bool freezeAddItem(FreezeRecord& f, uint8_t pid, const uint8_t* data, uint8_t n) {
  if (f.count >= FREEZE_MAX_ITEMS || n < 1 || n > FREEZE_ITEM_MAX || !data) return false;
  FreezeItem& it = f.item[f.count++];
  it.pid = pid;
  it.n = n;
  for (uint8_t i = 0; i < FREEZE_ITEM_MAX; i++) it.raw[i] = (i < n) ? data[i] : 0;
  return true;
}

static bool sameCodes(const DtcList& a, const DtcList& b) {
  if (a.count != b.count) return false;
  for (uint8_t i = 0; i < a.count; i++) {
    bool found = false;
    for (uint8_t j = 0; j < b.count && !found; j++) found = (a.code[i] == b.code[j]);
    if (!found) return false;
  }
  return true;
}

void freezeTriggerReset(FreezeTrigger& t) { t = FreezeTrigger(); }

bool freezeNeeded(FreezeTrigger& t, const DtcList& stored) {
  if (stored.count == 0) { t.tried = false; t.last = DtcList(); return false; }
  if (t.tried && sameCodes(t.last, stored)) return false;
  t.tried = true;
  t.last = stored;
  return true;
}

bool freezeWorthLogging(const FreezeRecord& f) { return f.code != 0 || f.count > 0; }
