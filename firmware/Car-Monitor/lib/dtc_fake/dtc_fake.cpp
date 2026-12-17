#include "dtc_fake.h"
#include <string.h>

static const char* const NO_DATA = "NO DATA\r\r";

struct Scenario {
  const char* name;
  const char* mil;        // answer to 0101
  const char* stored;     // answer to 03
  const char* pending;    // answer to 07
  bool        freeze;     // does the car have a freeze frame to give?
};

static const Scenario SCENARIOS[DTCFAKE_SCENARIOS] = {
  // 1: the typical case. Light on, two stored codes (P0420, P0133), one pending (P0171), freeze frame for P0420.
  { "light ON, 2 stored (P0420 P0133), 1 pending (P0171), freeze frame",
    "41 01 82 07 E5 00\r\r",
    "43 04 20 01 33 00 00\r\r",
    "47 01 71 00 00 00 00\r\r",
    true },
  // 2: nothing stored, light off, but a pending code (P0301) the car is watching.
  { "light off, no stored codes, 1 pending (P0301)",
    "41 01 00 07 E5 00\r\r",
    "43 00 00 00 00 00 00\r\r",
    "47 03 01 00 00 00 00\r\r",
    false },
  // 3: the car answered and has no codes at all (the "NONE" display).
  { "light off, the car answered: no codes",
    "41 01 00 07 E5 00\r\r",
    "43 00 00 00 00 00 00\r\r",
    "47 00 00 00 00 00 00\r\r",
    false },
  // 4: more codes than the screen shows, in the CAN layout (count byte first, numbered lines).
  { "light ON, 5 stored (CAN layout, more than the screen shows), 2 pending, freeze frame",
    "41 01 85 07 E5 00\r\r",
    "00C\r0: 43 05 04 20 01 33\r1: 03 01 01 71 02 17\r\r",
    "47 03 01 01 71 00 00\r\r",
    true },
  // 5: the car does not answer anything (key off, adapter without a car): everything must show "--", log nothing.
  { "the car does not answer (screen should show --, nothing logged)",
    "NO DATA\r\r", "NO DATA\r\r", "NO DATA\r\r", false },
};

struct FreezeAnswer { uint8_t pid; const char* reply; };
// The snapshot belongs to P0420: engine warm (83 C), 1726 rpm, 60 km/h, closed loop, fuel trims +12.5 % and +3.1 %.
static const FreezeAnswer FREEZE[] = {
  {0x02, "42 02 00 04 20\r\r"},
  {0x03, "42 03 00 02 00\r\r"},
  {0x04, "42 04 00 66\r\r"},
  {0x05, "42 05 00 7B\r\r"},
  {0x06, "42 06 00 90\r\r"},
  {0x07, "42 07 00 84\r\r"},
  {0x0B, "42 0B 00 28\r\r"},
  {0x0C, "42 0C 00 1A F8\r\r"},
  {0x0D, "42 0D 00 3C\r\r"},
  {0x0F, "42 0F 00 46\r\r"},
  {0x11, "42 11 00 33\r\r"},
};

static int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

const char* dtcFakeName(uint8_t scenario) {
  return (scenario >= 1 && scenario <= DTCFAKE_SCENARIOS) ? SCENARIOS[scenario - 1].name : "";
}

const char* dtcFakeReply(uint8_t scenario, const char* cmd) {
  if (scenario < 1 || scenario > DTCFAKE_SCENARIOS || !cmd) return nullptr;
  const Scenario& s = SCENARIOS[scenario - 1];
  if (strncmp(cmd, "0101", 4) == 0 && (cmd[4] == '\0' || cmd[5] == '\0')) return s.mil;
  if (strcmp(cmd, "03") == 0) return s.stored;
  if (strcmp(cmd, "07") == 0) return s.pending;
  if (cmd[0] == '0' && cmd[1] == '2' && strlen(cmd) == 6 && cmd[4] == '0' && cmd[5] == '0') {
    int hi = hexNibble(cmd[2]), lo = hexNibble(cmd[3]);
    if (hi < 0 || lo < 0 || !s.freeze) return NO_DATA;
    uint8_t pid = (uint8_t)(hi * 16 + lo);
    for (size_t i = 0; i < sizeof FREEZE / sizeof FREEZE[0]; i++)
      if (FREEZE[i].pid == pid) return FREEZE[i].reply;
  }
  return NO_DATA;
}
