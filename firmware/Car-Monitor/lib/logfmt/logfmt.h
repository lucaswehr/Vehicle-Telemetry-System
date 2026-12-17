#pragma once
#include <stdint.h>
#include <stddef.h>

constexpr uint8_t LOG_MAGIC             = 0xA5;
constexpr uint8_t LOG_FORMAT_VER        = 1;
constexpr size_t  LOG_FILE_HEADER_BYTES = 5;
constexpr size_t  LOG_HEADER_BYTES      = 11;   // magic, type, len, seq(4), time(4)
constexpr size_t  LOG_CRC_BYTES         = 2;
constexpr size_t  LOG_MAX_PAYLOAD       = 64;
constexpr size_t  LOG_MAX_RECORD        = LOG_HEADER_BYTES + LOG_MAX_PAYLOAD + LOG_CRC_BYTES;
constexpr size_t  GPS_PAYLOAD_BYTES     = 20;
constexpr size_t  ELM_PAYLOAD_BYTES     = 7;
constexpr size_t  BOOT_PAYLOAD_BYTES    = 1;
constexpr size_t  HEALTH_PAYLOAD_BYTES  = 24;
constexpr size_t  PERF_PAYLOAD_BYTES    = 24;
constexpr size_t  DTC_HEADER_BYTES      = 3;      // trouble code record: mode, light state, count; then 2 bytes per code
constexpr uint8_t LOG_DTC_MAX_CODES     = 16;     // must equal DTC_MAX in dtc.h (a test checks)
constexpr uint8_t ELM_RAW_MAX           = 4;      // longest mode 01 answer we store (4 data bytes)

// Status of one OBD reading. Anything but OK carries no data, so NO DATA can never look like 0.
constexpr uint8_t ELM_STATUS_OK         = 0;
constexpr uint8_t ELM_STATUS_NO_DATA    = 1;
constexpr uint8_t ELM_STATUS_ERROR      = 2;      // adapter/bus error, bad reply, unsupported PID

// Pseudo-PID for the adapter's own battery voltage (ATRV): millivolts, big-endian, in raw[0..1].
constexpr uint8_t ELM_PID_ADAPTER_VOLTAGE = 0xF0;

enum RecordType : uint8_t { REC_GPS = 1, REC_IMU = 2, REC_ELM = 3, REC_BOOT = 4, REC_HEALTH = 5, REC_PERF = 6, REC_DTC = 7, REC_FREEZE = 8 };

// Why the board last restarted. The numbers are the ESP32's own esp_reset_reason_t values, stored as they come.
constexpr uint8_t BOOT_UNKNOWN   = 0;
constexpr uint8_t BOOT_POWERON   = 1;    // power was applied (key on, plugged in)
constexpr uint8_t BOOT_EXTERNAL  = 2;    // reset pin / button
constexpr uint8_t BOOT_SOFTWARE  = 3;    // the firmware asked for it
constexpr uint8_t BOOT_PANIC     = 4;    // crash
constexpr uint8_t BOOT_INT_WDT   = 5;    // watchdogs: something hung
constexpr uint8_t BOOT_TASK_WDT  = 6;
constexpr uint8_t BOOT_WDT       = 7;
constexpr uint8_t BOOT_DEEPSLEEP = 8;
constexpr uint8_t BOOT_BROWNOUT  = 9;    // the supply voltage dipped too low
constexpr uint8_t BOOT_SDIO      = 10;
const char* bootReasonName(uint8_t reason);   // "power-on", "brownout", ...; "unknown" for any other number

struct GpsRecord {
  int32_t  latE7;           // degrees * 1e7
  int32_t  lonE7;
  uint16_t speedCentiMph;   // mph * 100
  int16_t  altDeciM;        // meters * 10
  uint16_t headingDeci;     // degrees * 10
  uint8_t  sats;
  uint8_t  status;          // 0 LINK_LOST, 1 NO_FIX, 2 OK
  uint32_t utcMs;           // GPS time of day in ms
};

struct ElmRecord {
  uint8_t pid;                  // mode 01 PID, or ELM_PID_ADAPTER_VOLTAGE
  uint8_t status;               // ELM_STATUS_*
  uint8_t nbytes;               // valid bytes in raw (0 unless status is OK)
  uint8_t raw[ELM_RAW_MAX];     // data bytes exactly as the car sent them (A, B, C, D)
};

struct BootRecord {
  uint8_t reason;           // BOOT_*
};

// Once a second while logging: the worst timings of the last second and a few counters, so a stall in the
// log can be traced to what caused it. Times are in microseconds; the counters are totals since boot.
struct HealthRecord {
  uint32_t maxLoopUs;       // slowest main-loop pass
  uint32_t maxFlushUs;      // slowest SD flush
  uint32_t maxDisplayUs;    // slowest screen update
  uint32_t dropped;         // records lost so far (card unavailable or write failed)
  uint32_t queueDrops;      // OBD readings lost between the Bluetooth task and the main loop
  uint32_t freeHeap;        // free RAM in bytes
};

// Once a second next to the health record: where the main loop spends its time, and how close buffers and stacks
// come to their limits. Kept as its own record type so older trip files and tools keep working unchanged.
// Times are the slowest of the last second, in microseconds. gpsRxPeak is out of the GPS serial buffer size:
// close to full means GPS text was about to be lost. Stack numbers are the least free bytes seen since boot.
struct PerfRecord {
  uint32_t maxGpsUs;        // slowest GPS read + parse
  uint32_t maxLoggerUs;     // slowest logger update (includes an SD flush when one falls due)
  uint32_t maxDashUs;       // slowest dashboard data update
  uint32_t gpsRxPeak;       // most bytes waiting in the GPS serial buffer
  uint32_t loopStackFree;   // least free stack of the main loop task, bytes
  uint32_t elmStackFree;    // least free stack of the OBD task, bytes
};

// Check engine light state at the moment a trouble code report was written.
constexpr uint8_t DTC_LIGHT_OFF     = 0;
constexpr uint8_t DTC_LIGHT_ON      = 1;
constexpr uint8_t DTC_LIGHT_UNKNOWN = 2;   // the car has not said

// Written when the car reports trouble codes (on connect, and again when the list changes), one record per read.
// `mode` is the OBD mode the codes came from: 0x03 stored, 0x07 pending, 0x0A permanent. count 0 means the car
// answered and has no codes of that kind. A read that got no answer writes nothing, so it can never look like
// "no codes". Codes are the two bytes exactly as the car sent them: 0x0301 is P0301.
struct DtcRecord {
  uint8_t  mode;
  uint8_t  light;                         // DTC_LIGHT_*
  uint8_t  count;                         // 0..LOG_DTC_MAX_CODES
  uint16_t code[LOG_DTC_MAX_CODES];
};

// Freeze frame: what the engine was doing when the car stored a trouble code (OBD mode 02, frame 0). The car keeps
// one snapshot; it is read once per new stored code. `code` is the trouble code the snapshot belongs to, as the two
// bytes the car sent (0 = the car did not say). Each item is one reading as the car sent it: a PID and its 1 or 2
// data bytes, kept raw like ELM records and converted by the tools. Only readings the car answered are included, so
// a missing PID is simply absent, never a made-up 0.
constexpr size_t  FREEZE_HEADER_BYTES = 3;        // code (2, big-endian), item count
constexpr uint8_t FREEZE_MAX_ITEMS    = 10;       // largest record: 3 + 10 * (2 + 2) = 43 bytes
constexpr uint8_t FREEZE_ITEM_MAX     = 2;        // data bytes per reading

struct FreezeItem {
  uint8_t pid;
  uint8_t n;                                      // 1 or 2
  uint8_t raw[FREEZE_ITEM_MAX];
};

struct FreezeRecord {
  uint16_t   code;
  uint8_t    count;                               // 0..FREEZE_MAX_ITEMS
  FreezeItem item[FREEZE_MAX_ITEMS];
};

struct Record {
  uint8_t  type;
  uint32_t seq;
  uint32_t tMs;
  uint8_t  len;
  uint8_t  payload[LOG_MAX_PAYLOAD];
};

enum class DecodeResult { OK, NEED_MORE, BAD_MAGIC, BAD_LEN, BAD_CRC };

uint16_t crc16(const uint8_t* data, size_t n);

size_t writeFileHeader(uint8_t* out, size_t cap);            // returns 5, or 0 if no room

// Generic encoder. Returns bytes written, or 0 on error (no room, payload too big).
size_t encodeRecord(uint8_t type, uint32_t seq, uint32_t tMs,
                    const uint8_t* payload, uint8_t len,
                    uint8_t* out, size_t cap);

size_t encodeGps(const GpsRecord& g, uint32_t seq, uint32_t tMs,
                 uint8_t* out, size_t cap);

// Returns 0 (nothing written) if nbytes > 4, if status > 2, or if status is not OK but nbytes != 0.
// Unused raw bytes are written as zero, so identical readings give identical records.
size_t encodeElm(const ElmRecord& e, uint32_t seq, uint32_t tMs,
                 uint8_t* out, size_t cap);

// Decode one record from the start of buf.
//   OK:        consumed = record size
//   NEED_MORE: consumed = 0 (wait for more bytes)
//   anything else: consumed = 1 (caller skips one byte and tries again)
DecodeResult decodeRecord(const uint8_t* buf, size_t n, Record& rec, size_t& consumed);

bool decodeGps(const Record& rec, GpsRecord& g);

// One byte: the reset reason. Any byte value is accepted (an unknown number is still worth keeping).
size_t encodeBoot(const BootRecord& b, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap);
bool decodeBoot(const Record& rec, BootRecord& b);   // false for the wrong type or length

size_t encodeHealth(const HealthRecord& h, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap);
bool decodeHealth(const Record& rec, HealthRecord& h);
size_t encodePerf(const PerfRecord& p, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap);
bool decodePerf(const Record& rec, PerfRecord& p);   // false for the wrong type or length

// Variable length: DTC_HEADER_BYTES + 2 * count. Encode returns 0 for a mode other than 03/07/0A, a light value
// above 2, or more than LOG_DTC_MAX_CODES codes. Decode returns false for the wrong type, a length that does not
// match the count, or any of those invalid values.
size_t encodeDtc(const DtcRecord& d, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap);
bool decodeDtc(const Record& rec, DtcRecord& d);

// Variable length: FREEZE_HEADER_BYTES + (2 + n) per item. Encode returns 0 for more than FREEZE_MAX_ITEMS items,
// an item with n outside 1..2, or no room. Decode returns false for the wrong type, or a length that does not
// match the items it describes (nothing left over, nothing missing).
size_t encodeFreeze(const FreezeRecord& f, uint32_t seq, uint32_t tMs, uint8_t* out, size_t cap);
bool decodeFreeze(const Record& rec, FreezeRecord& f);

// False for the wrong type or length, status > 2, nbytes > 4, or status != OK with nbytes != 0.
bool decodeElm(const Record& rec, ElmRecord& e);
