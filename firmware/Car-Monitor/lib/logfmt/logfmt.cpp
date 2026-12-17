#include "logfmt.h"
#include <string.h>

static void put16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static void put32(uint8_t* p, uint32_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = v >> 24;
}
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF
uint16_t crc16(const uint8_t* data, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= (uint16_t)data[i] << 8;
    for (int b = 0; b < 8; b++)
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

size_t writeFileHeader(uint8_t* out, size_t cap) {
  if (cap < LOG_FILE_HEADER_BYTES) return 0;
  out[0] = 'T'; out[1] = 'L'; out[2] = 'O'; out[3] = 'G';
  out[4] = LOG_FORMAT_VER;
  return LOG_FILE_HEADER_BYTES;
}

size_t encodeRecord(uint8_t type, uint32_t seq, uint32_t tMs,
                    const uint8_t* payload, uint8_t len,
                    uint8_t* out, size_t cap) {
  if (len > LOG_MAX_PAYLOAD) return 0;
  size_t total = LOG_HEADER_BYTES + len + LOG_CRC_BYTES;
  if (cap < total) return 0;

  out[0] = LOG_MAGIC;
  out[1] = type;
  out[2] = len;
  put32(out + 3, seq);
  put32(out + 7, tMs);
  if (len) memcpy(out + LOG_HEADER_BYTES, payload, len);
  put16(out + LOG_HEADER_BYTES + len, crc16(out, LOG_HEADER_BYTES + len));
  return total;
}

size_t encodeGps(const GpsRecord& g, uint32_t seq, uint32_t tMs,
                 uint8_t* out, size_t cap) {
  uint8_t p[GPS_PAYLOAD_BYTES];
  put32(p + 0,  (uint32_t)g.latE7);
  put32(p + 4,  (uint32_t)g.lonE7);
  put16(p + 8,  g.speedCentiMph);
  put16(p + 10, (uint16_t)g.altDeciM);
  put16(p + 12, g.headingDeci);
  p[14] = g.sats;
  p[15] = g.status;
  put32(p + 16, g.utcMs);
  return encodeRecord(REC_GPS, seq, tMs, p, GPS_PAYLOAD_BYTES, out, cap);
}

static bool elmValid(const ElmRecord& e) {
  if (e.status > ELM_STATUS_ERROR) return false;
  if (e.nbytes > ELM_RAW_MAX) return false;
  if (e.status != ELM_STATUS_OK && e.nbytes != 0) return false;
  return true;
}

size_t encodeElm(const ElmRecord& e, uint32_t seq, uint32_t tMs,
                 uint8_t* out, size_t cap) {
  if (!elmValid(e)) return 0;
  uint8_t p[ELM_PAYLOAD_BYTES] = {0};
  p[0] = e.pid;
  p[1] = e.status;
  p[2] = e.nbytes;
  for (uint8_t i = 0; i < e.nbytes; i++) p[3 + i] = e.raw[i];   // bytes past nbytes stay zero
  return encodeRecord(REC_ELM, seq, tMs, p, ELM_PAYLOAD_BYTES, out, cap);
}

size_t encodeBoot(const BootRecord& b, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap) {
  uint8_t p[BOOT_PAYLOAD_BYTES] = {b.reason};
  return encodeRecord(REC_BOOT, seq, tMs, p, BOOT_PAYLOAD_BYTES, out, cap);
}

bool decodeBoot(const Record& rec, BootRecord& b) {
  if (rec.type != REC_BOOT || rec.len != BOOT_PAYLOAD_BYTES) return false;
  b.reason = rec.payload[0];
  return true;
}

size_t encodeHealth(const HealthRecord& h, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap) {
  uint8_t p[HEALTH_PAYLOAD_BYTES];
  put32(p + 0,  h.maxLoopUs);
  put32(p + 4,  h.maxFlushUs);
  put32(p + 8,  h.maxDisplayUs);
  put32(p + 12, h.dropped);
  put32(p + 16, h.queueDrops);
  put32(p + 20, h.freeHeap);
  return encodeRecord(REC_HEALTH, seq, tMs, p, HEALTH_PAYLOAD_BYTES, out, cap);
}

bool decodeHealth(const Record& rec, HealthRecord& h) {
  if (rec.type != REC_HEALTH || rec.len != HEALTH_PAYLOAD_BYTES) return false;
  h.maxLoopUs    = get32(rec.payload + 0);
  h.maxFlushUs   = get32(rec.payload + 4);
  h.maxDisplayUs = get32(rec.payload + 8);
  h.dropped      = get32(rec.payload + 12);
  h.queueDrops   = get32(rec.payload + 16);
  h.freeHeap     = get32(rec.payload + 20);
  return true;
}

size_t encodePerf(const PerfRecord& p, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap) {
  uint8_t b[PERF_PAYLOAD_BYTES];
  put32(b + 0,  p.maxGpsUs);
  put32(b + 4,  p.maxLoggerUs);
  put32(b + 8,  p.maxDashUs);
  put32(b + 12, p.gpsRxPeak);
  put32(b + 16, p.loopStackFree);
  put32(b + 20, p.elmStackFree);
  return encodeRecord(REC_PERF, seq, tMs, b, PERF_PAYLOAD_BYTES, out, cap);
}

bool decodePerf(const Record& rec, PerfRecord& p) {
  if (rec.type != REC_PERF || rec.len != PERF_PAYLOAD_BYTES) return false;
  p.maxGpsUs      = get32(rec.payload + 0);
  p.maxLoggerUs   = get32(rec.payload + 4);
  p.maxDashUs     = get32(rec.payload + 8);
  p.gpsRxPeak     = get32(rec.payload + 12);
  p.loopStackFree = get32(rec.payload + 16);
  p.elmStackFree  = get32(rec.payload + 20);
  return true;
}

static bool dtcValid(const DtcRecord& d) {
  bool modeOk = (d.mode == 0x03 || d.mode == 0x07 || d.mode == 0x0A);
  return modeOk && d.light <= DTC_LIGHT_UNKNOWN && d.count <= LOG_DTC_MAX_CODES;
}

size_t encodeFreeze(const FreezeRecord& f, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap) {
  if (f.count > FREEZE_MAX_ITEMS) return 0;
  uint8_t b[FREEZE_HEADER_BYTES + FREEZE_MAX_ITEMS * (2 + FREEZE_ITEM_MAX)];
  size_t n = 0;
  b[n++] = (uint8_t)(f.code >> 8);
  b[n++] = (uint8_t)(f.code & 0xFF);
  b[n++] = f.count;
  for (uint8_t i = 0; i < f.count; i++) {
    const FreezeItem& it = f.item[i];
    if (it.n < 1 || it.n > FREEZE_ITEM_MAX) return 0;
    b[n++] = it.pid;
    b[n++] = it.n;
    for (uint8_t k = 0; k < it.n; k++) b[n++] = it.raw[k];
  }
  return encodeRecord(REC_FREEZE, seq, tMs, b, (uint8_t)n, out, cap);
}

bool decodeFreeze(const Record& rec, FreezeRecord& f) {
  if (rec.type != REC_FREEZE || rec.len < FREEZE_HEADER_BYTES) return false;
  FreezeRecord t = {};
  t.code  = (uint16_t)((rec.payload[0] << 8) | rec.payload[1]);
  t.count = rec.payload[2];
  if (t.count > FREEZE_MAX_ITEMS) return false;
  size_t pos = FREEZE_HEADER_BYTES;
  for (uint8_t i = 0; i < t.count; i++) {
    if (pos + 2 > rec.len) return false;
    FreezeItem& it = t.item[i];
    it.pid = rec.payload[pos];
    it.n   = rec.payload[pos + 1];
    pos += 2;
    if (it.n < 1 || it.n > FREEZE_ITEM_MAX || pos + it.n > rec.len) return false;
    for (uint8_t k = 0; k < it.n; k++) it.raw[k] = rec.payload[pos + k];
    pos += it.n;
  }
  if (pos != rec.len) return false;                 // leftover bytes: the record does not describe itself
  f = t;
  return true;
}

size_t encodeDtc(const DtcRecord& d, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap) {
  if (!dtcValid(d)) return 0;
  uint8_t b[DTC_HEADER_BYTES + 2 * LOG_DTC_MAX_CODES];
  b[0] = d.mode;
  b[1] = d.light;
  b[2] = d.count;
  for (uint8_t i = 0; i < d.count; i++) {          // as the car sends them: first byte (A), then B
    b[DTC_HEADER_BYTES + 2 * i]     = (uint8_t)(d.code[i] >> 8);
    b[DTC_HEADER_BYTES + 2 * i + 1] = (uint8_t)(d.code[i] & 0xFF);
  }
  return encodeRecord(REC_DTC, seq, tMs, b, (uint8_t)(DTC_HEADER_BYTES + 2 * d.count), out, cap);
}

bool decodeDtc(const Record& rec, DtcRecord& d) {
  if (rec.type != REC_DTC || rec.len < DTC_HEADER_BYTES) return false;
  DtcRecord t = {};
  t.mode  = rec.payload[0];
  t.light = rec.payload[1];
  t.count = rec.payload[2];
  if (!dtcValid(t) || rec.len != DTC_HEADER_BYTES + 2 * t.count) return false;
  for (uint8_t i = 0; i < t.count; i++)
    t.code[i] = (uint16_t)((rec.payload[DTC_HEADER_BYTES + 2 * i] << 8) | rec.payload[DTC_HEADER_BYTES + 2 * i + 1]);
  d = t;
  return true;
}

const char* bootReasonName(uint8_t reason) {
  switch (reason) {
    case BOOT_POWERON:   return "power-on";
    case BOOT_EXTERNAL:  return "reset button";
    case BOOT_SOFTWARE:  return "software restart";
    case BOOT_PANIC:     return "crash";
    case BOOT_INT_WDT:   return "interrupt watchdog";
    case BOOT_TASK_WDT:  return "task watchdog";
    case BOOT_WDT:       return "watchdog";
    case BOOT_DEEPSLEEP: return "deep sleep wake";
    case BOOT_BROWNOUT:  return "brownout";
    case BOOT_SDIO:      return "SDIO reset";
    default:             return "unknown";
  }
}

DecodeResult decodeRecord(const uint8_t* buf, size_t n, Record& rec, size_t& consumed) {
  consumed = 0;
  if (n == 0) return DecodeResult::NEED_MORE;
  if (buf[0] != LOG_MAGIC) { consumed = 1; return DecodeResult::BAD_MAGIC; }
  if (n < LOG_HEADER_BYTES) return DecodeResult::NEED_MORE;

  uint8_t len = buf[2];
  if (len > LOG_MAX_PAYLOAD) { consumed = 1; return DecodeResult::BAD_LEN; }

  size_t total = LOG_HEADER_BYTES + len + LOG_CRC_BYTES;
  if (n < total) return DecodeResult::NEED_MORE;

  uint16_t stored = get16(buf + LOG_HEADER_BYTES + len);
  if (crc16(buf, LOG_HEADER_BYTES + len) != stored) {
    consumed = 1;
    return DecodeResult::BAD_CRC;
  }

  rec.type = buf[1];
  rec.len  = len;
  rec.seq  = get32(buf + 3);
  rec.tMs  = get32(buf + 7);
  if (len) memcpy(rec.payload, buf + LOG_HEADER_BYTES, len);
  consumed = total;
  return DecodeResult::OK;
}

bool decodeGps(const Record& rec, GpsRecord& g) {
  if (rec.type != REC_GPS || rec.len != GPS_PAYLOAD_BYTES) return false;
  const uint8_t* p = rec.payload;
  g.latE7         = (int32_t)get32(p + 0);
  g.lonE7         = (int32_t)get32(p + 4);
  g.speedCentiMph = get16(p + 8);
  g.altDeciM      = (int16_t)get16(p + 10);
  g.headingDeci   = get16(p + 12);
  g.sats          = p[14];
  g.status        = p[15];
  g.utcMs         = get32(p + 16);
  return true;
}

bool decodeElm(const Record& rec, ElmRecord& e) {
  if (rec.type != REC_ELM || rec.len != ELM_PAYLOAD_BYTES) return false;
  ElmRecord t;
  t.pid    = rec.payload[0];
  t.status = rec.payload[1];
  t.nbytes = rec.payload[2];
  for (uint8_t i = 0; i < ELM_RAW_MAX; i++) t.raw[i] = rec.payload[3 + i];
  if (!elmValid(t)) return false;
  e = t;
  return true;
}
