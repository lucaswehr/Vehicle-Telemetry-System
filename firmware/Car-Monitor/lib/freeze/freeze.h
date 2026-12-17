#pragma once
#include <stdint.h>
#include <stddef.h>
#include "elm_parse.h"
#include "dtc.h"
#include "logfmt.h"      // FreezeRecord

// Freeze frame (OBD mode 02): when the car stores a trouble code it also saves what the engine was doing at that
// moment. Pure logic, no Bluetooth or Arduino calls, so it runs in native tests. The ELM task sends the requests and
// feeds the replies in here.
//
// The car keeps one snapshot (frame 0). We read it once per new stored code: ask PID 02 (which code the snapshot
// belongs to), then each reading in freezePids(). A reading that fails is left out, never stored as 0.

constexpr uint8_t FREEZE_PID_DTC        = 0x02;   // the trouble code that caused the snapshot (2 bytes, like mode 03)
constexpr uint8_t FREEZE_PID_FUEL_SYS   = 0x03;   // fuel system status (2 bytes: loop state of bank 1 and 2)

// The readings worth keeping, in the order they are asked. FREEZE_PID_DTC is asked first and is not in this list.
// Count is FREEZE_MAX_ITEMS (a test checks).
const uint8_t* freezePids(size_t& count);

// Data bytes a freeze frame answer carries for this PID (1 or 2), or 0 for a PID we do not keep.
uint8_t freezeDataBytes(uint8_t pid);

// Request text for one PID of frame 0, for example PID 0x0C gives "020C00" (without the carriage return).
// False if the buffer is too small (needs 7 bytes) or the PID is not one we keep.
bool freezeRequest(uint8_t pid, char* out, size_t cap);

// Decodes the adapter's answer to that request into the PID's data bytes, as the car sent them. Tolerant like the
// mode 01 parser (spaces, echo, SEARCHING..., several modules). On any status but OK `out` and `n` are untouched.
ElmStatus freezeParse(const char* raw, uint8_t pid, uint8_t* out, uint8_t& n);

// ----- building a record while the answers come in -----
void freezeBegin(FreezeRecord& f);                                    // empty record, code 0 (= not said)
void freezeSetCode(FreezeRecord& f, const uint8_t* data2);             // the answer to FREEZE_PID_DTC
bool freezeAddItem(FreezeRecord& f, uint8_t pid, const uint8_t* data, uint8_t n);   // false if full or n invalid

// Should we read a snapshot now, given the stored codes the car just reported?
// True once for each distinct non-empty list (order does not matter), and again after the list has been empty. An empty
// list returns false and re-arms the trigger. Call freezeTriggerReset at every key-on so each drive tries once.
struct FreezeTrigger {
  bool    tried = false;
  DtcList last;
};
void freezeTriggerReset(FreezeTrigger& t);
bool freezeNeeded(FreezeTrigger& t, const DtcList& stored);

// A snapshot is worth logging if it has a code or at least one reading. (A car that answers nothing logs nothing.)
bool freezeWorthLogging(const FreezeRecord& f);
