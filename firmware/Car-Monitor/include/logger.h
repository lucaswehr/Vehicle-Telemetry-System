#pragma once
#include "nmea.h"
#include "gps_status.h"
#include "sdstate.h"
#include "metrics.h"
#include "logfmt.h"

// Why the board restarted (an esp_reset_reason() value). It is written once, near the start of the first trip
// file of this run, so read_trip.py can say why each file begins.
void loggerSetBootReason(uint8_t reason);

bool loggerInit();                       // tries to mount once; returns true if logging started
void loggerUpdate(const GpsFix& fix, GpsStatus st, uint32_t fixCount);
// State: ARMED = card ready, waiting for the car to move (no file yet); LOGGING = trip file open;
// UNMOUNTED = card missing or failed; FULL = out of space.
// One OBD reading from the ELM327 task (call from the main loop only). Written like a GPS record.
void loggerLogElm(const ElmRecord& e, uint32_t tMs);

// Speed from the car (OBD PID 0D, km/h), one call per reading from the main loop. Starts a trip when the car has
// been moving for a few readings in a row, even with no GPS fix. readingOk is false for NO DATA / error answers.
void loggerNoteObdSpeed(bool readingOk, float kmh);

// The car's answers to the supported-PID questions (n <= 4). Written near the start of every trip file.
void loggerSetProbe(const ElmRecord* recs, const uint32_t* tMs, uint8_t n);

// Once-a-second health record (worst timings and counters). Does nothing unless a file is open.
void loggerLogHealth(const HealthRecord& h, uint32_t tMs);

SdState  loggerState();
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
