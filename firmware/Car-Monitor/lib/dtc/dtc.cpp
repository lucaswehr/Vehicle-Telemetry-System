#include "dtc.h"
#include <string.h>

// ---------- Descriptions ----------
// Sorted by code (a test checks that). Plain words, no abbreviations: "front" oxygen sensor = the one before the
// catalytic converter, "rear" = the one after it. Every text fits the display (38 characters at most).

struct DtcInfo { uint16_t code; const char* text; };

static const DtcInfo TABLE[] = {
  {0x0100, "Air flow sensor circuit fault"},
  {0x0101, "Air flow sensor reading off"},
  {0x0102, "Air flow sensor signal too low"},
  {0x0103, "Air flow sensor signal too high"},
  {0x0105, "Manifold pressure sensor fault"},
  {0x0106, "Manifold pressure reading off"},
  {0x0107, "Manifold pressure signal too low"},
  {0x0108, "Manifold pressure signal too high"},
  {0x0110, "Intake air temp sensor fault"},
  {0x0112, "Intake air temp signal too low"},
  {0x0113, "Intake air temp signal too high"},
  {0x0115, "Coolant temp sensor fault"},
  {0x0116, "Coolant temp reading off"},
  {0x0117, "Coolant temp signal too low"},
  {0x0118, "Coolant temp signal too high"},
  {0x0120, "Throttle position sensor fault"},
  {0x0121, "Throttle position reading off"},
  {0x0122, "Throttle position signal too low"},
  {0x0123, "Throttle position signal too high"},
  {0x0125, "Engine too cold for fuel control"},
  {0x0128, "Engine running too cold (thermostat?)"},
  {0x0130, "Front oxygen sensor fault (bank 1)"},
  {0x0131, "Front oxygen sensor low (bank 1)"},
  {0x0132, "Front oxygen sensor high (bank 1)"},
  {0x0133, "Front oxygen sensor slow (bank 1)"},
  {0x0134, "Front oxygen sensor dead (bank 1)"},
  {0x0135, "Front oxygen sensor heater (bank 1)"},
  {0x0136, "Rear oxygen sensor fault (bank 1)"},
  {0x0137, "Rear oxygen sensor low (bank 1)"},
  {0x0138, "Rear oxygen sensor high (bank 1)"},
  {0x0139, "Rear oxygen sensor slow (bank 1)"},
  {0x0140, "Rear oxygen sensor dead (bank 1)"},
  {0x0141, "Rear oxygen sensor heater (bank 1)"},
  {0x0150, "Front oxygen sensor fault (bank 2)"},
  {0x0151, "Front oxygen sensor low (bank 2)"},
  {0x0152, "Front oxygen sensor high (bank 2)"},
  {0x0153, "Front oxygen sensor slow (bank 2)"},
  {0x0154, "Front oxygen sensor dead (bank 2)"},
  {0x0155, "Front oxygen sensor heater (bank 2)"},
  {0x0156, "Rear oxygen sensor fault (bank 2)"},
  {0x0157, "Rear oxygen sensor low (bank 2)"},
  {0x0158, "Rear oxygen sensor high (bank 2)"},
  {0x0159, "Rear oxygen sensor slow (bank 2)"},
  {0x0160, "Rear oxygen sensor dead (bank 2)"},
  {0x0161, "Rear oxygen sensor heater (bank 2)"},
  {0x0170, "Fuel mixture fault (bank 1)"},
  {0x0171, "Running lean: too little fuel (bank 1)"},
  {0x0172, "Running rich: too much fuel (bank 1)"},
  {0x0173, "Fuel mixture fault (bank 2)"},
  {0x0174, "Running lean: too little fuel (bank 2)"},
  {0x0175, "Running rich: too much fuel (bank 2)"},
  {0x0200, "Fuel injector circuit fault"},
  {0x0201, "Fuel injector 1 circuit fault"},
  {0x0202, "Fuel injector 2 circuit fault"},
  {0x0203, "Fuel injector 3 circuit fault"},
  {0x0204, "Fuel injector 4 circuit fault"},
  {0x0205, "Fuel injector 5 circuit fault"},
  {0x0206, "Fuel injector 6 circuit fault"},
  {0x0207, "Fuel injector 7 circuit fault"},
  {0x0208, "Fuel injector 8 circuit fault"},
  {0x0230, "Fuel pump circuit fault"},
  {0x0300, "Random misfire in several cylinders"},
  {0x0301, "Cylinder 1 misfire"},
  {0x0302, "Cylinder 2 misfire"},
  {0x0303, "Cylinder 3 misfire"},
  {0x0304, "Cylinder 4 misfire"},
  {0x0305, "Cylinder 5 misfire"},
  {0x0306, "Cylinder 6 misfire"},
  {0x0307, "Cylinder 7 misfire"},
  {0x0308, "Cylinder 8 misfire"},
  {0x0325, "Knock sensor circuit fault"},
  {0x0335, "Crankshaft sensor circuit fault"},
  {0x0340, "Camshaft sensor circuit fault"},
  {0x0400, "Exhaust gas recirculation fault"},
  {0x0401, "Exhaust recirculation flow too low"},
  {0x0402, "Exhaust recirculation flow too high"},
  {0x0420, "Catalytic converter weak (bank 1)"},
  {0x0430, "Catalytic converter weak (bank 2)"},
  {0x0440, "Fuel vapor system fault"},
  {0x0441, "Fuel vapor purge flow fault"},
  {0x0442, "Small fuel vapor leak"},
  {0x0443, "Fuel vapor purge valve circuit fault"},
  {0x0446, "Fuel vapor vent circuit fault"},
  {0x0455, "Large fuel vapor leak (check gas cap)"},
  {0x0456, "Very small fuel vapor leak"},
  {0x0457, "Fuel vapor leak: gas cap loose?"},
  {0x0500, "Vehicle speed sensor fault"},
  {0x0505, "Idle speed control fault"},
  {0x0506, "Idle speed too low"},
  {0x0507, "Idle speed too high"},
  {0x0562, "Battery voltage too low"},
  {0x0563, "Battery voltage too high"},
  {0x0700, "Transmission control fault"},
  {0x1000, "Self-tests not finished yet"},   // Ford: the car has not finished its self-tests yet
};
static const size_t TABLE_N = sizeof TABLE / sizeof TABLE[0];

const char* dtcDescribe(uint16_t code) {
  size_t lo = 0, hi = TABLE_N;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (TABLE[mid].code == code) return TABLE[mid].text;
    if (TABLE[mid].code < code) lo = mid + 1; else hi = mid;
  }
  return nullptr;
}

size_t dtcDescriptionCount() { return TABLE_N; }
uint16_t dtcDescriptionCode(size_t i) { return i < TABLE_N ? TABLE[i].code : 0; }
const char* dtcDescriptionText(size_t i) { return i < TABLE_N ? TABLE[i].text : nullptr; }

// ---------- Text <-> bytes ----------

void dtcFormat(uint16_t code, char* out) {
  static const char HEX[] = "0123456789ABCDEF";
  uint8_t a = (uint8_t)(code >> 8), b = (uint8_t)(code & 0xFF);
  out[0] = "PCBU"[a >> 6];                 // top two bits: powertrain, chassis, body, network
  out[1] = (char)('0' + ((a >> 4) & 3));   // 0 = the same on every car, 1 = maker-specific, ...
  out[2] = HEX[a & 15];
  out[3] = HEX[b >> 4];
  out[4] = HEX[b & 15];
  out[5] = '\0';
}

bool dtcRequest(uint8_t mode, char* out, size_t cap) {
  if (mode != DTC_MODE_STORED && mode != DTC_MODE_PENDING && mode != DTC_MODE_PERMANENT) return false;
  if (!out || cap < 3) return false;
  out[0] = "0123456789ABCDEF"[mode >> 4];
  out[1] = "0123456789ABCDEF"[mode & 15];
  out[2] = '\0';
  return true;
}

// ---------- Decoding a reply ----------

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool startsWith(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

// Same meaning as the one in elm_parse.cpp, so a failure reads the same in both places.
static ElmStatus classifyError(const char* c) {
  if (strcmp(c, "NODATA") == 0)                return ElmStatus::NO_DATA;
  if (startsWith(c, "UNABLETOCONNECT"))        return ElmStatus::UNABLE_TO_CONNECT;
  if (strcmp(c, "?") == 0)                     return ElmStatus::UNKNOWN_COMMAND;
  if (strstr(c, "ERROR") != nullptr || startsWith(c, "BUSINIT") || startsWith(c, "BUSBUSY") ||
      startsWith(c, "BUFFERFULL") || startsWith(c, "LVRESET") || startsWith(c, "STOPPED"))
    return ElmStatus::BUS_ERROR;
  return ElmStatus::BAD_FORMAT;
}

static void addCode(DtcList& l, uint16_t code) {
  for (uint8_t i = 0; i < l.count; i++) if (l.code[i] == code) return;   // several modules, same code
  if (l.count >= DTC_MAX) { l.overflow = true; return; }
  l.code[l.count++] = code;
}

enum class FrameKind : uint8_t { OTHER, REPLY, NEGATIVE };

// One reply frame: 43 <codes...> for mode 03 (47 for 07, 4A for 0A).
//   Older cars (J1850, ISO 9141, KWP): always three code pairs, padded with 00 00.   -> even byte count
//   CAN cars: one count byte, then that many pairs, nothing padded.                  -> odd byte count
// A frame that arrived as several numbered lines ("0:", "1:", ...) is always CAN, and its last line may be
// padded with zeros, so there the count byte decides.
static FrameKind readFrame(const uint8_t* b, size_t n, uint8_t mode, bool numberedLines, DtcList& out) {
  if (n >= 2 && b[0] == 0x7F && b[1] == mode) return FrameKind::NEGATIVE;
  if (n < 2 || b[0] != (uint8_t)(mode + 0x40)) return FrameKind::OTHER;   // a bare "43" is truncated
  const uint8_t* d = b + 1;
  size_t r = n - 1;
  size_t pairs;
  if (numberedLines || (r % 2 == 1)) {
    size_t declared = d[0];
    d++; r--;
    pairs = (declared < r / 2) ? declared : r / 2;
  } else {
    pairs = r / 2;
  }
  for (size_t i = 0; i < pairs; i++) {
    uint16_t code = (uint16_t)((d[2 * i] << 8) | d[2 * i + 1]);
    if (code != 0) addCode(out, code);   // 00 00 is padding, never a code
  }
  return FrameKind::REPLY;
}

// Collects the bytes of the frame being read and hands it to readFrame().
struct Collector {
  uint8_t   bytes[48];
  size_t    n = 0;
  bool      numbered = false;
  uint8_t   mode = 0;
  DtcList   found;
  bool      gotReply = false;
  ElmStatus problem = ElmStatus::BAD_FORMAT;   // the most informative failure seen so far

  void flush() {
    if (n == 0) return;
    FrameKind k = readFrame(bytes, n, mode, numbered, found);
    if (k == FrameKind::REPLY) gotReply = true;
    else if (k == FrameKind::NEGATIVE && problem == ElmStatus::BAD_FORMAT) problem = ElmStatus::NEGATIVE_RESPONSE;
    n = 0;
    numbered = false;
  }
  // Appends hex text (even length) as bytes. False if it does not fit or is not hex.
  bool append(const char* hex) {
    size_t len = strlen(hex);
    if (len % 2 != 0 || n + len / 2 > sizeof bytes) return false;
    for (size_t i = 0; i < len; i++) if (hexVal(hex[i]) < 0) return false;
    for (size_t i = 0; i < len; i += 2) bytes[n++] = (uint8_t)(hexVal(hex[i]) * 16 + hexVal(hex[i + 1]));
    return true;
  }
};

ElmStatus dtcParse(const char* raw, uint8_t mode, DtcList& list) {
  char echo[3];
  if (!raw || !dtcRequest(mode, echo, sizeof echo)) return ElmStatus::BAD_FORMAT;

  Collector c;
  c.mode = mode;

  const char* p = raw;
  while (*p) {
    // Take one line (ended by CR or LF) and compact it: upper case, no spaces, no '>' prompt.
    char line[96];
    size_t n = 0;
    bool tooLong = false;
    while (*p && *p != '\r' && *p != '\n') {
      char ch = *p++;
      if (ch == ' ' || ch == '\t' || ch == '>') continue;
      if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
      if (n + 1 < sizeof line) line[n++] = ch; else tooLong = true;
    }
    while (*p == '\r' || *p == '\n') p++;
    line[n] = '\0';
    if (n == 0 || tooLong) continue;

    const char* s = line;
    if (startsWith(s, "SEARCHING...")) s += 12;           // may be glued to the next text
    if (*s == '\0' || strcmp(s, echo) == 0) continue;      // blank, or our own command echoed back

    // A numbered line of a multi-line CAN reply: "0:4304..." then "1:...". Line 0 starts a new frame.
    if (strlen(s) >= 2 && hexVal(s[0]) >= 0 && s[1] == ':') {
      if (s[0] == '0') c.flush();
      c.numbered = true;
      if (!c.append(s + 2)) { c.n = 0; c.numbered = false; }
      continue;
    }

    size_t len = strlen(s);
    bool hex = (len % 2 == 0);
    for (size_t i = 0; hex && i < len; i++) if (hexVal(s[i]) < 0) hex = false;

    if (!hex) {
      ElmStatus e = classifyError(s);   // also covers the odd-length byte-count line before a numbered reply
      if (e != ElmStatus::BAD_FORMAT && c.problem == ElmStatus::BAD_FORMAT) c.problem = e;
      continue;
    }

    c.flush();            // finish any numbered frame before this one
    if (c.append(s)) c.flush();
    else c.n = 0;
  }
  c.flush();

  if (!c.gotReply) return c.problem;
  list = c.found;
  return ElmStatus::OK;
}
