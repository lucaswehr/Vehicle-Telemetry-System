#pragma once
#include <stdint.h>

// Canned replies from a pretend car, for bench testing the check engine light, trouble codes and freeze frame
// without a real fault. Pure data and a lookup: no Bluetooth or Arduino calls. The ELM task feeds these replies to
// the same parsers, queues, logger and screen as real ones, so a serial key on the bench exercises the whole path.
//
// The replies use the layouts real adapters produce: the 2001 Taurus style (three padded pairs per line, several
// lines for several modules) in most scenarios and the CAN style (a count byte first, numbered lines) in one.

constexpr uint8_t DTCFAKE_SCENARIOS = 5;      // scenario numbers are 1..DTCFAKE_SCENARIOS; 0 means off (the real car)

// One-line description of a scenario, for the serial monitor. "" for 0 or an unknown number.
const char* dtcFakeName(uint8_t scenario);

// The adapter's text for one command the firmware sends: "0101" (with or without a trailing answer-count digit),
// "03", "07", or "02<pid>00" for a freeze frame reading. nullptr for scenario 0 or an unknown number. A command the
// pretend car does not know answers "NO DATA", like a real car.
const char* dtcFakeReply(uint8_t scenario, const char* cmd);
