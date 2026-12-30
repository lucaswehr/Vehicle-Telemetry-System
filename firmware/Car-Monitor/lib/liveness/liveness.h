#pragma once
#include <stdint.h>

// "Is that task still alive?" for a task that says so by writing a timestamp (a heartbeat).
// Pure code with no Arduino calls, so it runs in native tests.
//
// The SD card task writes the time of its latest pass. The main loop checks it every pass and, if the heartbeat has
// gone stale, stops resetting the hardware watchdog, so the chip reboots about WDT_TIMEOUT_S later. That is how a hung
// SD task gets the same fix a hung loop() always had: a restart, and a fresh trip file.
//
// 30 s is longer than any card stall measured (1.1 s) and longer than the 15 s the SD queue can absorb, so a slow card
// never causes a reboot. A card that is merely slow is a data-loss question, answered by the dropped counter.
constexpr uint32_t SD_TASK_STALE_MS = 30000UL;

// True when the heartbeat is older than limitMs. Safe across the millis() wrap at 49.7 days.
// A heartbeat that is slightly in the FUTURE (the other task stored it just after this one read the clock) is
// not stale: without that rule the unsigned subtraction would wrap to a huge age and trigger a reboot.
bool beatIsStale(uint32_t nowMs, uint32_t lastBeatMs, uint32_t limitMs);
