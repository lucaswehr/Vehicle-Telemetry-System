#pragma once
#include "nmea.h"
#include "gps_status.h"
#include "sdstate.h"
#include "metrics.h"
#include "logfmt.h"

// Why the board restarted (an esp_reset_reason() value). It is written once, near the start of the first trip
// file of this run, so read_trip.py can say why each file begins.
void loggerSetBootReason(uint8_t reason);

// The OBD adapter's link is in KEY_OFF (the car stopped answering). Call every loop from main. A trip file is closed
// when the car has been still with the key off for a couple of minutes, or still for 15 minutes (lib/tripend).
void loggerSetKeyOff(bool keyOff);

bool loggerInit();                       // tries to mount once; returns true if logging started
void loggerUpdate(const GpsFix& fix, GpsStatus st, uint32_t fixCount);
// State: ARMED = card ready, waiting for the car to move (no file yet); LOGGING = trip file open;
// UNMOUNTED = card missing or failed; FULL = out of space.
// One OBD reading from the ELM327 task (call from the main loop only). Written like a GPS record.
void loggerLogElm(const ElmRecord& e, uint32_t tMs);

// The car's answers to the supported-PID questions (n <= 4). Written near the start of every trip file.
void loggerSetProbe(const ElmRecord* recs, const uint32_t* tMs, uint8_t n);

// Once-a-second health record (worst timings and counters). Does nothing unless a file is open.
void loggerLogHealth(const HealthRecord& h, uint32_t tMs);

// Once-a-second timing and headroom record (see PerfRecord). Does nothing unless a file is open.
void loggerLogPerf(const PerfRecord& p, uint32_t tMs);

// A trouble-code report (stored or pending codes plus the check engine light). The latest of each kind is kept in
// memory and written near the start of every trip file, because the car is usually read at key-on, before the trip
// file exists. If a file is open it is also written now, so changes during the drive are recorded when they happen.
void loggerLogDtc(const DtcRecord& d, uint32_t tMs);

// A freeze frame: the engine's readings when the car stored a code. Kept in memory and written near the start of
// every trip file (like the code reports), and written now if a file is open. A new stored-code report clears the
// kept one first, so a frame for codes that are gone is never written into a later trip.
void loggerLogFreeze(const FreezeRecord& f, uint32_t tMs);

// Forget the kept trouble-code reports and freeze frame, so they are not written into the next trip file. Used when
// the bench "fake codes" switch is turned off.
void loggerForgetCodes();

SdState  loggerState();
bool loggerTripEnded();                 // true from the moment a trip file was closed because the car parked until the next file opens
const char* loggerPath();                // the trip file being written ("" when none)
uint32_t loggerRecords();                // records written into the log (or buffered for it)
uint32_t loggerDropped();                // records lost because the card was unavailable or a write failed
uint32_t loggerWriteErrors();
uint32_t loggerRemounts();               // successful re-mounts after a failure
uint32_t loggerMountFailures();
uint32_t loggerFreeMb();                 // estimated free space on the card, in MB

// Timing, in microseconds (see lib/metrics).
Stat loggerFlushTakeWindow();            // flush durations since the last call; resets the window
const Stat& loggerFlushTotal();          // flush durations since boot
uint32_t loggerMountMaxUs();             // longest single SD.begin()/open attempt since boot

// The SD card runs in its own task (see the comment at the top of logger.cpp); the main loop only queues records.
// How full the queue between them got, in bytes, since the last call (resets the peak). The queue size is
// loggerQueueBytes(). A peak near that size means the SD task is falling behind.
uint32_t loggerQueuePeakTake();
uint32_t loggerQueueBytes();
uint32_t loggerTaskStackFree();          // least stack the SD task has had free, in bytes
// False once the SD task has not completed a pass for 30 s (hung). The main loop then stops resetting the watchdog so the
// chip reboots and logging starts again in a new file. Always true if the task never started.
bool loggerTaskAlive();
