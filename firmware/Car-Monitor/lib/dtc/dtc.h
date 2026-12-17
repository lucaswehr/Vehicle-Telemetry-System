#pragma once
#include <stdint.h>
#include <stddef.h>
#include "elm_parse.h"

// Pure logic for reading diagnostic trouble codes (the codes behind the check engine light). No Bluetooth
// or Arduino calls, so it runs in native tests. The hardware layer sends the request text and hands the
// adapter's reply to dtcParse().
//
// Three modes can be asked:
//   03  stored codes (the ones that turn the check engine light on)
//   07  pending codes (seen once, not confirmed yet)
//   0A  permanent codes (cannot be cleared by erasing, only by the car re-testing itself)
// Reading never changes anything in the car. Clearing codes (mode 04) is deliberately not part of this.

constexpr uint8_t DTC_MODE_STORED    = 0x03;
constexpr uint8_t DTC_MODE_PENDING   = 0x07;
constexpr uint8_t DTC_MODE_PERMANENT = 0x0A;

constexpr uint8_t DTC_MAX = 16;   // codes kept per read; more than this sets `overflow`

// A code is kept as the two bytes the car sends, A in the high byte: 0x0301 is P0301.
struct DtcList {
  uint16_t code[DTC_MAX];
  uint8_t  count = 0;
  bool     overflow = false;   // the car reported more codes than DTC_MAX
};

// Builds the request text for a mode ("03", "07" or "0A", without the carriage return). False for any other
// mode or if the buffer is too small. No answer-count digit is added: several modules may reply.
bool dtcRequest(uint8_t mode, char* out, size_t cap);

// Decodes the adapter's text reply to that request. Tolerant of what real adapters do: spaces, lower case,
// echoed command, "SEARCHING...", the ">" prompt, several modules answering (duplicates are merged), and
// both reply layouts (a count byte first on CAN cars, three padded pairs per frame on older cars such as
// the 2001 Taurus).
// OK with count 0 means the car answered and reported no codes. Any other status (NO_DATA, BUS_ERROR, ...)
// means the car did NOT answer, which is not the same as "no codes"; `list` is left untouched then, so a
// failed read can never look like a clean bill of health.
ElmStatus dtcParse(const char* raw, uint8_t mode, DtcList& list);

// Writes the code as text, for example 0x0301 gives "P0301". `out` must hold 6 bytes.
void dtcFormat(uint16_t code, char* out);

// A short plain-English description (38 characters at most) for the common codes, or nullptr if this table does not know
// the code. A nullptr is normal for maker-specific codes; show the code itself then.
const char* dtcDescribe(uint16_t code);

// For tests: the table is sorted by code, so these let a test check order and length.
size_t   dtcDescriptionCount();
uint16_t dtcDescriptionCode(size_t i);
const char* dtcDescriptionText(size_t i);
