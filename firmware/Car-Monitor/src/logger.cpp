#include <Arduino.h>
#include <SD.h>
#include <atomic>
#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logger.h"
#include "dtc.h"
#include "logfmt.h"
#include "tripname.h"
#include "sdstate.h"
#include "metrics.h"
#include "movetrigger.h"
#include "tripend.h"
#include "preroll.h"
#include "recring.h"
#include "liveness.h"

// Two tasks share this file, and each owns its own variables:
//
//   MAIN LOOP (the "producer"): turns GPS fixes and OBD readings into encoded records, decides when a drive starts
//   and ends, and pushes everything into a ring buffer (lib/recring). It never touches the card, so a slow write
//   cannot make it late for the GPS.
//
//   SD TASK (the "consumer"): the only code that touches the card. It pops messages off the ring and mounts the card,
//   opens and closes trip files, writes and flushes, and keeps the directory entry saved. Whatever it takes to do
//   that (a 700 ms file open, a 350 ms flush) only delays the SD task.
//
// What crosses between them: the ring (main to SD task), and a few std::atomic values the SD task publishes
// (card state, counters, which trip file is open). Nothing else is shared.

static const int SD_CS_PIN = 5;
static const uint32_t SD_SPI_HZ = 4000000;   // use whichever speed passed your SD test

// File names use local dates. The GPS reports UTC; this is the zone's standard-time offset in whole
// hours (-8 = Pacific). US daylight saving time (+1 hour) is applied automatically from the GPS date.
static const int LOCAL_STD_OFFSET_HOURS = -8;

// A trip file is only created once the car is really moving (see lib/movetrigger: a valid fix and a
// speed above START_SPEED_MPH for several records in a row). For bench testing at a desk, build with
// -DLOG_WITHOUT_MOVEMENT (the "bench" environment in platformio.ini) to start logging right away.
#ifdef LOG_WITHOUT_MOVEMENT
static const bool START_WITHOUT_MOVEMENT = true;
#else
static const bool START_WITHOUT_MOVEMENT = false;
#endif

static_assert(LOG_MAX_RECORD <= PREROLL_SLOT_BYTES, "pre-roll slots must hold the largest record");
static_assert(LOG_MAX_RECORD <= RECRING_MAX_PAYLOAD, "the ring must hold the largest record");

// ---- The ring between the two tasks ------------------------------------------------------------------------------
// About 15 seconds of log data at the measured ~520 bytes a second, and enough for the 100-record lead-in that is
// pushed in one go when a drive starts. (Costs 8 KB of RAM.)
static const uint32_t RING_BYTES = 8192;
static uint8_t ringStore[RING_BYTES];
static RecRing ring;
enum : uint8_t { MSG_REC = 1, MSG_OPEN = 2, MSG_END = 3 };   // one encoded record / open a trip file / close it
enum : uint8_t { END_KEY_OFF = 0, END_STILL = 1 };            // why the drive ended (for boot.log)

// ---- Owned by the SD TASK (after loggerInit; the main loop must not touch these) ----------------------------------
static File     file;
static uint8_t  buf[512];
static size_t   used = 0;
static uint16_t pendingRecs = 0;             // records sitting in buf, not yet on the card
static uint32_t lastFlushMs = 0, lastCommitMs = 0;
static uint8_t  commitFails = 0;             // times the file could not be reopened after a close
static bool     commitOff = false;           // after COMMIT_GIVE_UP failures, stop closing files (log as before)
static const uint8_t COMMIT_GIVE_UP = 3;
static uint32_t records = 0, taskDropped = 0, writeErrors = 0;
static char     path[40] = "";
static SdHealth health;
static SdSpace  space;
static TaskHandle_t sdTaskHandle = nullptr;

// Timing (microseconds), written by the SD task and read (and reset) by the main loop: guarded by a short lock.
static Stat     flushWin, flushAll;
static portMUX_TYPE statMux = portMUX_INITIALIZER_UNLOCKED;
static std::atomic<uint32_t> mountMaxUs{0};

// ---- Published by the SD task, read by the main loop ----------------------------------------------------------------
static std::atomic<uint8_t>  pubState{(uint8_t)SdState::UNMOUNTED};
static std::atomic<uint32_t> pubRecords{0}, pubDropped{0}, pubWriteErrors{0}, pubRemounts{0}, pubMountFailures{0}, pubFreeMb{0};
static std::atomic<uint8_t>  pubOpenedSession{0};   // id of the drive whose file is open (0 = none yet)
static std::atomic<uint8_t>  pubFailedSession{0};   // id of the drive whose file could not be opened
static std::atomic<uint32_t> pubBeatMs{0};          // the SD task's heartbeat: millis() at the end of its latest pass

// ---- Owned by the MAIN LOOP ---------------------------------------------------------------------------------------------
static uint32_t seq = 0, lastFixCount = 0;
static uint32_t mainDropped = 0;             // records lost because the ring was full, or no card while driving
static MoveTrigger trigger;                  // start of drive, from the GPS speed
static TripEnd  tripEnd;                     // end of drive: the car parked (see lib/tripend)
static bool     tripEnded = false;           // the last trip file was closed because the car parked
static bool     keyOffNow = false;           // the OBD adapter's link is in KEY_OFF
static bool     session = false;             // a drive is in progress: records go into the ring, not the lead-in buffer
static uint8_t  sessionId = 0;               // which drive (1..255, wraps), so the acknowledgements can be matched
static bool     sessionHadBoot = false;      // the boot record went out with this drive's lead-in
static bool     endPending = false;          // the drive is over but the END message has not fitted into the ring yet
static uint8_t  endReason = END_STILL;
static const uint8_t PROBE_MAX = 4;          // the supported-PID answers (PIDs 00, 20, 40, 60)
static ElmRecord probeRec[PROBE_MAX];
static uint32_t  probeT[PROBE_MAX];
static uint8_t   probeN = 0;
static DtcRecord dtcLast[2];                  // latest code report per kind: [0] stored, [1] pending
static uint32_t  dtcLastT[2];
static bool      dtcHave[2] = {false, false};
static FreezeRecord freezeLast;                // latest freeze frame, written at the start of each trip file
static uint32_t     freezeLastT = 0;
static bool         freezeHave = false;
static PreRoll  preroll;                     // the last few seconds, kept while no file is open
static uint8_t  bootReason = BOOT_UNKNOWN;   // why the board restarted (see loggerSetBootReason)
static bool     bootPending = false;         // not yet written to a trip file

// ======================================================================================================================
//  SD TASK SIDE
// ======================================================================================================================

// A short text diary on the card (boot.log): one line per important event, so a missing trip can be explained
// afterwards. It is opened, appended to and closed each time, and stops growing at 32 KB. Failures are ignored.
static void bootLog(const char* fmt, ...) {
  char line[96];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  Serial.println(line);
  File f = SD.open("/boot.log", FILE_APPEND);          // FILE_WRITE would erase the file each time
  if (!f) return;
  if (f.size() < 32768) {
    char out[128];
    int n = snprintf(out, sizeof out, "%lu ms: %s\r\n", (unsigned long)millis(), line);
    if (n > 0) f.write((const uint8_t*)out, (size_t)n);
  }
  f.close();
}

// Copies the SD task's numbers where the main loop can read them. Called after every pass of the task.
static void publish() {
  pubRecords.store(records, std::memory_order_relaxed);
  pubDropped.store(taskDropped, std::memory_order_relaxed);
  pubWriteErrors.store(writeErrors, std::memory_order_relaxed);
  pubRemounts.store(health.remounts, std::memory_order_relaxed);
  pubMountFailures.store(health.mountFailures, std::memory_order_relaxed);
  pubFreeMb.store((uint32_t)(space.freeBytes >> 20), std::memory_order_relaxed);
  pubState.store((uint8_t)health.state, std::memory_order_release);   // last: the path above is complete by now
}

static void recordFlushTime(uint32_t dt) {
  portENTER_CRITICAL(&statMux);
  statRecord(flushWin, dt);
  statRecord(flushAll, dt);
  portEXIT_CRITICAL(&statMux);
}

// Close everything and release the card so a later SD.begin() starts from a clean state.
static void dropCard() {
  if (file) file.close();
  SD.end();
  used = 0;
  taskDropped += pendingRecs;                // whatever was buffered is lost
  records -= pendingRecs;
  pendingRecs = 0;
  Serial.println("SD: card lost, will retry");
}

// Writes the buffer. Returns false if the write failed.
static bool flushBuf() {
  if (!file || used == 0) return true;
  uint32_t t0 = micros();
  size_t bytes = used;
  bool ok = (file.write(buf, used) == used);
  if (ok) {
    file.flush();
    ok = (bool)file && !file.getWriteError() && SD.exists(path);
  }
  lastFlushMs = millis();
  if (ok) {
    spaceConsume(space, bytes);
    used = 0;
    pendingRecs = 0;
  } else {
    writeErrors++;
  }
  recordFlushTime(micros() - t0);
  return ok;
}

// Closes the trip file and reopens it for appending. Closing is what makes the card save the file's name and
// size (its directory entry); flush() alone does not, and the car cuts the power with the file open. A trip
// that was only ever flushed can end up as data on the card with no file to show for it.
// FILE_APPEND, not FILE_WRITE: on the ESP32 FILE_WRITE starts the file over. Returns false if it could not be reopened.
static bool commitTripFile() {
  if (commitOff) return true;                // given up: the file stays open, as it did before this feature
  uint32_t t0 = micros();
  file.close();
  file = SD.open(path, FILE_APPEND);
  lastCommitMs = millis();
  recordFlushTime(micros() - t0);            // counted with the flushes: both are time spent waiting on the card
  if (file) { commitFails = 0; return true; }
  if (++commitFails >= COMMIT_GIVE_UP) commitOff = true;   // a card that cannot reopen its own file: do not keep trying
  return false;
}

// Out of space: close the file and stop until the next power-up.
static void stopFull() {
  if (file) file.close();
  SD.end();
  sdOnFull(health);
  Serial.println("SD: card full, logging stopped");
}

// Handle the result of a flush: tolerate a one-off failure (the buffer is kept and retried),
// but give up on the file after SD_MAX_WRITE_FAILS in a row.
static void noteFlush(bool ok) {
  if (sdOnWriteResult(health, ok, millis())) { dropCard(); return; }
  if (ok && health.state == SdState::LOGGING && spaceIsFull(space)) stopFull();
}

// Deletes the oldest trip files (and only files that match this logger's trip names) until enough
// space is free or none are left. Runs at mount time, when the car is not yet moving.
static uint64_t freeSpaceByDeletingOldest(uint64_t freeBytes) {
  for (int pass = 0; pass < 500 && !spaceCleanupDone(freeBytes); pass++) {
    File root = SD.open("/");
    if (!root) break;
    char oldest[48] = "";
    uint32_t oldestKey = 0xFFFFFFFFu, oldestSize = 0;
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      uint32_t key;
      if (!f.isDirectory() && parseTripName(f.name(), key) && key < oldestKey) {
        const char* nm = f.name();
        snprintf(oldest, sizeof oldest, "/%s", nm[0] == '/' ? nm + 1 : nm);
        oldestKey = key;
        oldestSize = (uint32_t)f.size();
      }
      f.close();
    }
    root.close();
    if (oldest[0] == '\0') break;            // nothing left that we may delete
    if (!SD.remove(oldest)) break;
    Serial.printf("SD: low space, deleted %s\n", oldest);
    freeBytes += oldestSize;
  }
  return freeBytes;
}

// Times a mount attempt: SD.begin() blocks while it looks for the card, which stalls the loop.
static bool mountCard();
static bool timedMount() {
  uint32_t t0 = micros();
  bool ok = mountCard();
  uint32_t dt = micros() - t0;
  if (dt > mountMaxUs.load(std::memory_order_relaxed)) mountMaxUs.store(dt, std::memory_order_relaxed);
  return ok;
}

// Mount the card and measure free space (deleting the oldest trips if it is nearly full).
// No file is created here: that waits for the car to move.
static bool mountCard() {
  if (!SD.begin(SD_CS_PIN, SPI, SD_SPI_HZ)) return false;
  uint64_t freeBytes = SD.totalBytes() - SD.usedBytes();
  if (spaceNeedsCleanup(freeBytes)) freeBytes = freeSpaceByDeletingOldest(freeBytes);
  spaceInit(space, freeBytes);
  Serial.printf("SD: ready, about %lu MB free\n", (unsigned long)(freeBytes >> 20));
  return true;
}

// Picks the file name: the local date plus the first unused trip number, for example
// /2026-11-09_trip2.bin. Falls back to /trip_0001.bin style if the GPS has no usable date.
static void chooseTripPath(char* out, size_t cap, const GpsFix& fix) {
  uint32_t ddmmyy;
  int offset = LOCAL_STD_OFFSET_HOURS + (usDstActive(fix.utcDate, fix.utcTime, LOCAL_STD_OFFSET_HOURS) ? 1 : 0);
  if (utcToLocalDate(fix.utcDate, fix.utcTime, offset, ddmmyy)) {
    for (int n = 1; n < 1000; n++) {
      if (!tripName(out, cap, ddmmyy, n)) break;
      if (!SD.exists(out)) return;
    }
  }
  for (int n = 1; n < 10000; n++) {
    snprintf(out, cap, "/trip_%04d.bin", n);
    if (!SD.exists(out)) return;
  }
}

// Creates the trip file and writes its header, then saves the file's name on the card. The lead-in (the last few
// seconds before the drive started) and everything after it arrive as ordinary messages behind the OPEN message.
static bool openTripFile(const GpsFix& fix) {
  char name[40];
  chooseTripPath(name, sizeof name, fix);
  file = SD.open(name, FILE_WRITE);
  if (!file) return false;
  strncpy(path, name, sizeof path - 1);
  path[sizeof path - 1] = '\0';

  used = writeFileHeader(buf, sizeof buf);
  pendingRecs = 0;
  if (!flushBuf()) return false;
  if (!commitTripFile()) return false;       // saves the name now, so the file is listed from the first second
  Serial.printf("logging to %s\n", path);
  bootLog("trip file opened: %s", path);
  return true;
}

// OPEN message: create the file, move the state machine on, and tell the main loop how it went.
static void handleOpen(uint8_t id, uint32_t utcDate, uint32_t utcTime) {
  if (health.state != SdState::ARMED) {      // no card, or a file is somehow already open: nothing to open
    publish();
    pubFailedSession.store(id, std::memory_order_release);
    return;
  }
  GpsFix fix;
  fix.utcDate = utcDate;
  fix.utcTime = utcTime;
  bool ok = openTripFile(fix);
  if (!ok) bootLog("trip file FAILED to open or write");
  if (sdOnFileResult(health, ok, millis())) {
    dropCard();                              // could not create the file: release the card and retry the mount
  } else if (spaceIsFull(space)) {
    stopFull();
  }
  publish();
  if (ok && health.state == SdState::LOGGING) pubOpenedSession.store(id, std::memory_order_release);
  else pubFailedSession.store(id, std::memory_order_release);
}

// END message: the drive is over. Write what is buffered, close the file and go back to waiting for the next drive.
// Without this the file stays open and the logger keeps writing a parked car's GPS records until the power is cut.
static void handleEnd(uint8_t reason) {
  if (health.state != SdState::LOGGING) return;
  bool ok = flushBuf();
  if (!ok) { taskDropped += pendingRecs; records -= pendingRecs; }
  used = 0;
  pendingRecs = 0;
  if (file) file.close();
  char done[40];
  strncpy(done, path, sizeof done - 1);
  done[sizeof done - 1] = '\0';
  sdOnTripEnd(health);
  bootLog("trip ended (%s): %s%s", reason == END_KEY_OFF ? "parked, key off" : "parked, still 15 min", done,
          ok ? "" : ", last write failed");
}

// REC message: one finished record for the open file's buffer (flushing first if it is full).
static void handleRecord(const uint8_t* rec, size_t n) {
  if (health.state != SdState::LOGGING) { taskDropped++; return; }   // no open file (card lost, or the open failed)
  if (used + n > sizeof buf) noteFlush(flushBuf());
  if (health.state != SdState::LOGGING || used + n > sizeof buf) { taskDropped++; return; }
  memcpy(buf + used, rec, n);
  used += n;
  pendingRecs++;
  records++;
}

static void sdTask(void*) {
  uint8_t kind, msg[RECRING_MAX_PAYLOAD];
  size_t n;
  for (;;) {
    // 1. Card not available: retry with backoff. NOTE: SD.begin() blocks while it waits for a card. Only this task waits.
    if (health.state == SdState::UNMOUNTED && sdShouldRetry(health, millis())) {
      bool ok = timedMount();
      sdOnMountResult(health, ok, millis());
      if (ok) {
        bootLog("SD: recovered (remount #%lu)", (unsigned long)health.remounts);
        if (spaceIsFull(space)) stopFull();
      }
    }

    // 2. Everything the main loop has sent since last time, in order.
    for (int handled = 0; handled < 64 && recRingPop(ring, kind, msg, n); handled++) {
      if (kind == MSG_REC) {
        handleRecord(msg, n);
      } else if (kind == MSG_OPEN && n == 9) {
        uint32_t d, t;
        memcpy(&d, msg + 1, 4);
        memcpy(&t, msg + 5, 4);
        handleOpen(msg[0], d, t);
      } else if (kind == MSG_END && n == 2) {
        handleEnd(msg[1]);
      }
    }

    // 3. Flush at least once a second.
    if (health.state == SdState::LOGGING && used > 0 && millis() - lastFlushMs >= 1000)
      noteFlush(flushBuf());

    // 4. Every few seconds, right after a flush, close and reopen the file so its directory entry is saved.
    if (health.state == SdState::LOGGING && used == 0 && sdCommitDue(lastCommitMs, millis())) {
      if (!commitTripFile() && sdOnFileLost(health, millis())) {
        writeErrors++;
        dropCard();                          // the file is gone: release the card and retry the mount
      }
    }

    publish();
    pubBeatMs.store(millis(), std::memory_order_release);   // "still alive" (see loggerTaskAlive)
    vTaskDelay(pdMS_TO_TICKS(5));            // also lets the idle task run
  }
}

// ======================================================================================================================
//  MAIN LOOP SIDE
// ======================================================================================================================

static void pushRecord(const uint8_t* rec, size_t n) {
  if (!recRingPush(ring, MSG_REC, rec, n)) mainDropped++;   // the SD task has fallen about 15 s behind
}

// A drive has started: ask the SD task to open a file, then send the lead-in and the things every file begins with.
// If the file cannot be opened the SD task says so (pubFailedSession) and serviceSession() undoes this.
static void startSession(const GpsFix& fix) {
  uint8_t id = (uint8_t)(sessionId + 1);
  if (id == 0) id = 1;
  uint8_t open[9];
  open[0] = id;
  memcpy(open + 1, &fix.utcDate, 4);
  memcpy(open + 5, &fix.utcTime, 4);
  if (!recRingPush(ring, MSG_OPEN, open, sizeof open)) { mainDropped++; return; }
  sessionId = id;
  session = true;
  tripEnded = false;
  endPending = false;
  sessionHadBoot = false;
  tripEndStart(tripEnd, millis(), keyOffNow);

  for (uint8_t i = 0; i < preRollCount(preroll); i++) {
    size_t n = 0;
    const uint8_t* r = preRollGet(preroll, i, n);
    if (r) pushRecord(r, n);
  }
  preRollClear(preroll);
  uint8_t rec[LOG_MAX_RECORD];
  if (bootPending) {                         // why this run started, once, right after the lead-in
    BootRecord b = {bootReason};
    size_t n = encodeBoot(b, seq++, millis(), rec, sizeof rec);
    if (n) { pushRecord(rec, n); bootPending = false; sessionHadBoot = true; }
  }
  for (uint8_t i = 0; i < probeN; i++) {     // which PIDs the car supports: in every file, so each one says it
    size_t n = encodeElm(probeRec[i], seq++, probeT[i], rec, sizeof rec);
    if (n) pushRecord(rec, n);
  }
  for (uint8_t i = 0; i < 2; i++) {          // the latest trouble-code reports, so each file says what the car reported
    if (!dtcHave[i]) continue;
    size_t n = encodeDtc(dtcLast[i], seq++, dtcLastT[i], rec, sizeof rec);
    if (n) pushRecord(rec, n);
  }
  if (freezeHave) {
    size_t n = encodeFreeze(freezeLast, seq++, freezeLastT, rec, sizeof rec);
    if (n) pushRecord(rec, n);
  }
}

// Called every loop: has the SD task told us the drive's file never opened, or that the card was lost or filled up?
static void serviceSession() {
  if (!session) return;
  uint8_t failed = pubFailedSession.load(std::memory_order_acquire);
  uint8_t opened = pubOpenedSession.load(std::memory_order_acquire);
  bool over = false;
  if (failed == sessionId) {
    over = true;
    if (sessionHadBoot) bootPending = true;  // the boot record went to a file that never opened: send it with the next one
  } else if (opened == sessionId && pubState.load(std::memory_order_acquire) != (uint8_t)SdState::LOGGING) {
    over = true;                             // the file was open and then the card was lost or filled up
  }
  if (!over) return;
  session = false;
  endPending = false;
  tripEnded = false;                         // a lost card is not a finished trip
  triggerReset(trigger);
  preRollClear(preroll);
}

// The drive is over: tell the SD task. The END message must not be lost, so it is retried every loop until it fits.
static void trySendEnd() {
  uint8_t m[2] = {sessionId, endReason};
  if (!recRingPush(ring, MSG_END, m, sizeof m)) return;
  endPending = false;
  session = false;
  tripEnded = true;
  triggerReset(trigger);
  preRollClear(preroll);
}

void loggerSetKeyOff(bool keyOff) { keyOffNow = keyOff; }

void loggerSetBootReason(uint8_t reason) {
  bootReason = reason;
  bootPending = true;
}

bool loggerInit() {
  recRingInit(ring, ringStore, RING_BYTES);
  bool ok = timedMount();
  sdOnMountResult(health, ok, millis());
  if (ok) bootLog("boot: card mounted, %lu MB free, waiting for movement", (unsigned long)(space.freeBytes >> 20));
  if (!ok) Serial.println("SD: mount failed, will keep retrying");
  else if (spaceIsFull(space)) stopFull();
  publish();
  pubBeatMs.store(millis(), std::memory_order_release);
  // Core 1, same priority as loop(): the two take turns, so a busy card slows the loop a little but never stops it.
  // (Core 0 would leave the loop a whole core, but its idle task is watched by the watchdog and a long mount would trip it.)
  if (xTaskCreatePinnedToCore(sdTask, "sdlog", 8192, nullptr, 1, &sdTaskHandle, 1) != pdPASS)
    Serial.println("SD: could not start the SD task, nothing will be logged");
  return ok;
}

void loggerUpdate(const GpsFix& fix, GpsStatus st, uint32_t fixCount) {
  serviceSession();
  if (endPending) trySendEnd();

  // A new position update arrived: build the record. The sequence number always advances,
  // so records lost during an outage show up as a sequence gap in read_trip.py.
  if (fixCount != lastFixCount) {
    lastFixCount = fixCount;

    uint32_t t = fix.utcTime;                // hhmmss
    GpsRecord g;
    g.latE7         = (int32_t)lround(fix.lat * 1e7);
    g.lonE7         = (int32_t)lround(fix.lon * 1e7);
    g.speedCentiMph = (uint16_t)lroundf(fix.speedMph * 100.0f);
    g.altDeciM      = (int16_t)lroundf(fix.altM * 10.0f);
    g.headingDeci   = (uint16_t)lroundf(fix.headingDeg * 10.0f);
    g.sats          = fix.sats;
    g.utcMs         = (t / 10000) * 3600000UL + ((t / 100) % 100) * 60000UL + (t % 100) * 1000UL;

    bool good = (st == GpsStatus::OK) && fix.valid;
    g.status = good ? 2 : (st == GpsStatus::LINK_LOST ? 0 : 1);  // 0 LINK_LOST, 1 NO_FIX, 2 OK

    if (!good) {
      g.latE7 = 0;
      g.lonE7 = 0;
      g.speedCentiMph = 0;
      g.altDeciM = 0;
      g.headingDeci = 0;
    }

    // The drive is over once the car has parked (not in the bench build, where nothing ever moves).
    if (session && !endPending && !START_WITHOUT_MOVEMENT) {
      bool mv = tripIsMoving(good, fix.speedMph, keyOffNow);
      if (tripEndUpdate(tripEnd, millis(), mv, keyOffNow)) {
        endReason = keyOffNow ? END_KEY_OFF : END_STILL;
        endPending = true;
        trySendEnd();
      }
    }

    uint8_t rec[LOG_MAX_RECORD];
    size_t n = encodeGps(g, seq++, millis(), rec, sizeof rec);
    if (n) {
      bool moving = START_WITHOUT_MOVEMENT || (good && fix.speedMph > START_SPEED_MPH);

      if (session) {
        pushRecord(rec, n);
      } else {
        // No file open. Keep the last few seconds so the start of the drive is not lost.
        preRollPush(preroll, rec, n);
        SdState sd = (SdState)pubState.load(std::memory_order_acquire);
        if (sd == SdState::ARMED) {
          bool go = START_WITHOUT_MOVEMENT ||
                    triggerOnRecord(trigger, good, fix.speedMph);
          if (go) startSession(fix);
        } else if (moving && sd != SdState::LOGGING) {
          mainDropped++;                     // driving, but no card (UNMOUNTED) or no space (FULL)
        }
      }
    }
  }
}

// One OBD reading. It goes through the same ring as the GPS records, so the file stays in the order the
// records were made and the sequence numbers cover both kinds.
void loggerLogElm(const ElmRecord& e, uint32_t tMs) {
  uint8_t rec[LOG_MAX_RECORD];
  size_t n = encodeElm(e, seq++, tMs, rec, sizeof rec);
  if (!n) return;
  if (session) {
    pushRecord(rec, n);
  } else if ((SdState)pubState.load(std::memory_order_acquire) == SdState::ARMED) {
    preRollPush(preroll, rec, n);            // keep the lead-in to the drive, like GPS records
  }
}

// The car's answers to "which PIDs do you support". Kept in memory and written near the start of each trip file
// (a lead-in buffer would have overwritten them long before the drive began). If a file is already open they
// are written now.
void loggerSetProbe(const ElmRecord* recs, const uint32_t* tMs, uint8_t n) {
  probeN = n > PROBE_MAX ? PROBE_MAX : n;
  for (uint8_t i = 0; i < probeN; i++) { probeRec[i] = recs[i]; probeT[i] = tMs[i]; }
  if (session) {
    for (uint8_t i = 0; i < probeN; i++) loggerLogElm(probeRec[i], probeT[i]);
  }
}

// A trouble-code report. Kept for the next trip file, and written now if a file is already open.
void loggerLogDtc(const DtcRecord& d, uint32_t tMs) {
  uint8_t i = (d.mode == DTC_MODE_PENDING) ? 1 : 0;
  if (d.mode != DTC_MODE_STORED && d.mode != DTC_MODE_PENDING) return;
  dtcLast[i] = d;
  dtcLastT[i] = tMs;
  dtcHave[i] = true;
  if (d.mode == DTC_MODE_STORED) freezeHave = false;    // the snapshot, if there is one, follows this report
  if (!session) return;
  uint8_t rec[LOG_MAX_RECORD];
  size_t n = encodeDtc(d, seq++, tMs, rec, sizeof rec);
  if (n) pushRecord(rec, n);
}

void loggerForgetCodes() {
  dtcHave[0] = dtcHave[1] = false;
  freezeHave = false;
}

// A freeze frame. Kept for the next trip file, and written now if a file is already open.
void loggerLogFreeze(const FreezeRecord& f, uint32_t tMs) {
  freezeLast = f;
  freezeLastT = tMs;
  freezeHave = true;
  if (!session) return;
  uint8_t rec[LOG_MAX_RECORD];
  size_t n = encodeFreeze(f, seq++, tMs, rec, sizeof rec);
  if (n) pushRecord(rec, n);
}

// One-second health record. Only written while a drive is in progress (it would crowd the lead-in buffer otherwise).
void loggerLogHealth(const HealthRecord& h, uint32_t tMs) {
  if (!session) return;
  uint8_t rec[LOG_MAX_RECORD];
  size_t n = encodeHealth(h, seq++, tMs, rec, sizeof rec);
  if (n) pushRecord(rec, n);
}

void loggerLogPerf(const PerfRecord& p, uint32_t tMs) {
  if (!session) return;
  uint8_t rec[LOG_MAX_RECORD];
  size_t n = encodePerf(p, seq++, tMs, rec, sizeof rec);
  if (n) pushRecord(rec, n);
}

SdState  loggerState()         { return (SdState)pubState.load(std::memory_order_acquire); }
bool loggerTripEnded()          { return tripEnded; }
// The file name is written by the SD task before it publishes LOGGING, and not changed until the next drive opens.
const char* loggerPath()       { return loggerState() == SdState::LOGGING ? path : ""; }
uint32_t loggerRecords()       { return pubRecords.load(std::memory_order_relaxed); }
uint32_t loggerDropped()       { return mainDropped + pubDropped.load(std::memory_order_relaxed); }
uint32_t loggerWriteErrors()   { return pubWriteErrors.load(std::memory_order_relaxed); }
uint32_t loggerRemounts()      { return pubRemounts.load(std::memory_order_relaxed); }
uint32_t loggerMountFailures() { return pubMountFailures.load(std::memory_order_relaxed); }
uint32_t loggerFreeMb()        { return pubFreeMb.load(std::memory_order_relaxed); }

Stat loggerFlushTakeWindow() {
  portENTER_CRITICAL(&statMux);
  Stat out = flushWin;
  statReset(flushWin);
  portEXIT_CRITICAL(&statMux);
  return out;
}
const Stat& loggerFlushTotal() { return flushAll; }       // read for printing only; a torn read would show one odd number
uint32_t loggerMountMaxUs()    { return mountMaxUs.load(std::memory_order_relaxed); }

uint32_t loggerQueuePeakTake() {
  uint32_t p = recRingPeek(ring);
  recRingResetStats(ring);
  return p;
}
uint32_t loggerQueueBytes()    { return RING_BYTES; }
// Has the SD task gone silent for SD_TASK_STALE_MS? main_full stops resetting the watchdog if so (see lib/liveness).
// True if the task never started: a reboot loop would not bring it back and would take the display down with it.
bool loggerTaskAlive() {
  if (!sdTaskHandle) return true;
  return !beatIsStale(millis(), pubBeatMs.load(std::memory_order_acquire), SD_TASK_STALE_MS);
}
uint32_t loggerTaskStackFree() { return sdTaskHandle ? (uint32_t)uxTaskGetStackHighWaterMark(sdTaskHandle) : 0; }
