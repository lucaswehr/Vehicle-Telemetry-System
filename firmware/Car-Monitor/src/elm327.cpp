#include <Arduino.h>
#include <BluetoothSerial.h>
#include <string.h>
#include "elm327.h"
#include "elm_parse.h"
#include "elm_poll.h"
#include "freeze.h"
#include "dtc_fake.h"

// ----- settings -----
static const uint8_t  ADAPTER_ADDR[6] = {0x00, 0x10, 0xCC, 0x4F, 0x36, 0x03};   // your adapter ("OBDII")
static const char*    ADAPTER_NAME    = "OBDII";
static const char*    ADAPTER_PIN     = "1234";
static const uint32_t REPLY_MS        = 1500;     // normal reply timeout (queries take about 65 ms)
static const uint32_t SEARCH_REPLY_MS = 12000;    // after a silent car the adapter may be searching for the protocol
static const uint32_t INIT_REPLY_MS   = 3000;
static const uint32_t DTC_REPLY_MS    = 3000;     // trouble-code replies can span several frames
static const uint8_t  RESPONSES_HINT  = 1;        // "010C1": reply as soon as one answer arrives (4x faster)
// ---------------------

static BluetoothSerial SerialBT;
static bool btUp = false;
static ElmPoll elmPoll;

static ElmSnapshot snap;
static portMUX_TYPE snapMux = portMUX_INITIALIZER_UNLOCKED;
static QueueHandle_t logQueue = nullptr;
static QueueHandle_t dtcQueue = nullptr;          // code reports for the logger (rare: start of trip and changes)
static ElmDtcState dtcState;                      // guarded by snapMux
static DtcWatch dtcW;                             // used by the ELM task only
static QueueHandle_t freezeQueue = nullptr;       // freeze frames for the logger (rare: once per new stored code)
static FreezeTrigger freezeTrig;                  // used by the ELM task only
static volatile uint8_t fakeScenario = 0;         // bench switch (see elmFakeNext): 0 = the real car
static uint8_t fakeApplied = 0;                   // ELM task only: the scenario the code watcher was last started for
static volatile uint32_t queueDrops = 0;

static void setLink(ElmLink l) {
  portENTER_CRITICAL(&snapMux);
  snap.link = l;
  portEXIT_CRITICAL(&snapMux);
}

static void setSample(Sample ElmSnapshot::*field, float v, uint32_t now) {
  portENTER_CRITICAL(&snapMux);
  sampleSet(snap.*field, v, now);
  portEXIT_CRITICAL(&snapMux);
}

void elmGetSnapshot(ElmSnapshot& out) {
  portENTER_CRITICAL(&snapMux);
  out = snap;
  portEXIT_CRITICAL(&snapMux);
}

bool elmPopLog(ElmLogItem& out) {
  return logQueue && xQueueReceive(logQueue, &out, 0) == pdTRUE;
}

uint8_t elmFakeNext() {
  uint8_t n = (uint8_t)((fakeScenario + 1) % (DTCFAKE_SCENARIOS + 1));
  fakeScenario = n;
  return n;
}

uint8_t elmFakeScenario() { return fakeScenario; }

bool elmPopFreeze(ElmFreezeItem& out) {
  return freezeQueue && xQueueReceive(freezeQueue, &out, 0) == pdTRUE;
}

bool elmPopDtc(ElmDtcItem& out) {
  return dtcQueue && xQueueReceive(dtcQueue, &out, 0) == pdTRUE;
}

void elmGetDtcState(ElmDtcState& out) {
  portENTER_CRITICAL(&snapMux);
  out = dtcState;
  portEXIT_CRITICAL(&snapMux);
}

uint32_t elmQueueDrops() { return queueDrops; }

// ---------- talking to the adapter ----------

static void drainInput() {
  while (SerialBT.available()) SerialBT.read();
}

// Sends one command and waits for the '>' prompt. True if a complete reply arrived in time.
static bool sendAndWait(const char* cmd, ElmReplyBuffer& b, uint32_t timeoutMs) {
  drainInput();
  elmReplyReset(b);
  uint32_t t0 = millis();
  SerialBT.print(cmd);
  SerialBT.print('\r');
  while (!b.complete && millis() - t0 < timeoutMs) {
    while (!b.complete && SerialBT.available()) {
      char c = (char)SerialBT.read();
      elmFeed(b, &c, 1);
    }
    if (!b.complete) vTaskDelay(1);
  }
  return b.complete;
}

static bool startBluetooth() {
  if (btUp) return true;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  SerialBT.setPin(ADAPTER_PIN, (uint8_t)strlen(ADAPTER_PIN));
#else
  SerialBT.setPin(ADAPTER_PIN);
#endif
  btUp = SerialBT.begin("ESP32-OBD", true);      // true = we are the master, the adapter is the slave
  return btUp;
}

static bool runInit() {
  ElmInit s;
  ElmReplyBuffer b;
  while (!elmInitDone(s) && !elmInitFailed(s)) {
    const char* cmd = elmInitCommand(s);
    bool got = sendAndWait(cmd, b, strcmp(cmd, "ATZ") == 0 ? 5000 : INIT_REPLY_MS);
    if (!got) { s.fails++; continue; }
    elmInitOnReply(s, elmReplyText(b));
  }
  return elmInitDone(s);
}

// Connects (by address first, then by name) and runs the start-up commands. Blocks for seconds; that is
// why this whole file runs in its own task.
static bool connectAndInit() {
  if (!startBluetooth()) return false;
  if (SerialBT.connected()) SerialBT.disconnect();
  uint8_t addr[6];
  memcpy(addr, ADAPTER_ADDR, sizeof addr);
  bool ok = SerialBT.connect(addr) && SerialBT.connected(3000);
  if (!ok) ok = SerialBT.connect(String(ADAPTER_NAME)) && SerialBT.connected(3000);
  if (!ok) return false;
  if (!runInit()) { SerialBT.disconnect(); return false; }
  return true;
}

// ---------- one request ----------

struct Result {
  ElmStatus status;
  uint8_t   raw[4];
  uint8_t   n;
  float     value;
};

static Result doRequest(const PollRequest& req, bool carAnsweredLast) {
  Result r = {ElmStatus::BAD_FORMAT, {0, 0, 0, 0}, 0, 0.0f};
  ElmReplyBuffer b;
  if (req.kind == PollKind::VOLTAGE) {
    bool got = sendAndWait(ELM_CMD_VOLTAGE, b, REPLY_MS);
    float v = 0;
    r.status = got ? elmParseVoltage(elmReplyText(b), v) : ElmStatus::BAD_FORMAT;
    if (r.status == ElmStatus::OK) {
      uint16_t mv = pollVoltageMv(v);
      r.raw[0] = (uint8_t)(mv >> 8);
      r.raw[1] = (uint8_t)(mv & 0xFF);
      r.n = 2;
      r.value = v;
    }
    return r;
  }
  char cmd[8];
  if (!elmMode01Request(req.pid, cmd, sizeof cmd, RESPONSES_HINT)) return r;
  bool got = sendAndWait(cmd, b, carAnsweredLast ? REPLY_MS : SEARCH_REPLY_MS);
  if (!got) return r;
  r.status = elmParseMode01Raw(elmReplyText(b), req.pid, r.raw, r.n);
  if (r.status == ElmStatus::OK) {
    float v = 0;
    if (elmParseMode01(elmReplyText(b), req.pid, v) == ElmStatus::OK) r.value = v;
  }
  return r;
}

static void storeValue(uint8_t pid, float v, uint32_t now) {
  switch (pid) {
    case PID_RPM:               setSample(&ElmSnapshot::rpm, v, now); break;
    case PID_SPEED_KMH:         setSample(&ElmSnapshot::speedKmh, v, now); break;
    case PID_THROTTLE_PCT:      setSample(&ElmSnapshot::throttlePct, v, now); break;
    case PID_ENGINE_LOAD_PCT:   setSample(&ElmSnapshot::loadPct, v, now); break;
    case PID_MAF_GPS:           setSample(&ElmSnapshot::mafGps, v, now); break;
    case PID_COOLANT_C:         setSample(&ElmSnapshot::coolantC, v, now); break;
    case POLL_PID_VOLTAGE:      setSample(&ElmSnapshot::volts, v, now); break;
    default: break;             // other PIDs are only logged
  }
}

static void queueLog(uint32_t tMs, uint8_t pid, uint8_t status, const uint8_t* raw, uint8_t n) {
  if (!logQueue) return;
  ElmLogItem it;
  it.tMs = tMs;
  it.pid = pid;
  it.status = status;
  it.nbytes = (status == POLL_LOG_OK) ? n : 0;
  memset(it.raw, 0, sizeof it.raw);
  if (it.nbytes) memcpy(it.raw, raw, it.nbytes);
  if (xQueueSend(logQueue, &it, 0) != pdTRUE) queueDrops++;
}

static const uint8_t PROBE_MAX = 4;
static ElmLogItem probeItems[PROBE_MAX];
static volatile uint8_t probeCount = 0;               // set last, so the main loop never sees a half-filled list

uint8_t elmProbeCount() { return probeCount; }
bool elmProbeGet(uint8_t i, ElmLogItem& out) {
  if (i >= probeCount) return false;
  out = probeItems[i];
  return true;
}

// Asks which PIDs the car supports (PIDs 00, 20, 40, 60: each answers with a 32-bit list, and its last bit says
// whether the next list exists). Prints them and keeps the answers for the logger (elmProbeGet), which writes them
// near the start of each trip file. Runs once, the first time the car answers; it does not touch the polling counters.
static void probeSupportedPids() {
  Serial.print("ELM: PIDs this car supports:");
  bool any = false;
  uint8_t got = 0;
  for (uint8_t base = 0x00; base <= 0x60; base += 0x20) {
    PollRequest req = {PollKind::PID, base};
    Result r = doRequest(req, true);
    ElmLogItem& it = probeItems[got++];
    it.tMs = millis();
    it.pid = base;
    it.status = elmLogStatus(r.status);
    it.nbytes = (it.status == POLL_LOG_OK) ? r.n : 0;
    memset(it.raw, 0, sizeof it.raw);
    if (it.nbytes) memcpy(it.raw, r.raw, it.nbytes);
    if (r.status != ElmStatus::OK || r.n != 4) break;
    for (uint8_t i = 0; i < 32; i++) {
      if (r.raw[i / 8] & (0x80 >> (i % 8))) {
        Serial.printf(" %02X", (unsigned)(base + i + 1));
        any = true;
      }
    }
    if (!(r.raw[3] & 0x01)) break;                  // no further list
  }
  probeCount = got;
  Serial.println(any ? "" : " (no answer)");
}

// One question for the car's trouble-code and freeze-frame answers: sent to the adapter, or answered from the canned
// replies when the bench switch is on. Everything after this (parsers, queues, logging, screen) is the real path.
static bool askCar(const char* cmd, ElmReplyBuffer& b, uint32_t timeoutMs) {
  uint8_t sc = fakeScenario;
  if (!sc) return sendAndWait(cmd, b, timeoutMs);
  elmReplyReset(b);
  const char* text = dtcFakeReply(sc, cmd);
  if (!text) return false;
  elmFeed(b, text, strlen(text));
  elmFeed(b, ">", 1);                               // the adapter's prompt: the reply is complete
  return b.complete;
}

// Reads the freeze frame (OBD mode 02, frame 0): which code the snapshot belongs to, then each reading in
// freezePids(). A reading the car does not answer is left out; three failures in a row end the attempt, so a car
// without mode 02 costs a few seconds once per drive. Logged only if the car answered something.
static void runFreeze() {
  ElmReplyBuffer b;
  char cmd[8];
  FreezeRecord f;
  freezeBegin(f);
  size_t count = 0;
  const uint8_t* pids = freezePids(count);
  uint8_t failsInARow = 0;
  for (int i = -1; i < (int)count && failsInARow < 3; i++) {
    uint8_t pid = (i < 0) ? FREEZE_PID_DTC : pids[i];
    if (!freezeRequest(pid, cmd, sizeof cmd)) continue;
    bool got = askCar(cmd, b, REPLY_MS);
    uint8_t d[4];
    uint8_t n = 0;
    ElmStatus st = got ? freezeParse(elmReplyText(b), pid, d, n) : ElmStatus::BAD_FORMAT;
    if (st != ElmStatus::OK) { failsInARow++; continue; }
    failsInARow = 0;
    if (pid == FREEZE_PID_DTC) freezeSetCode(f, d);
    else                       freezeAddItem(f, pid, d, n);
  }
  if (!freezeWorthLogging(f) || !freezeQueue) return;
  ElmFreezeItem it;
  it.tMs = millis();
  it.rec = f;
  if (xQueueSend(freezeQueue, &it, 0) != pdTRUE) queueDrops++;
}

// Asks the car one trouble-code question chosen by lib/dtc_watch: the light (PID 01 01), or the stored (mode 03) or
// pending (mode 07) codes. A failed or missing answer is handed to the watcher as a failure and changes nothing on the
// screen, so "the car did not answer" is never shown or logged as "no codes".
static void runDtcAsk(DtcAsk ask) {
  ElmReplyBuffer b;
  char cmd[8];
  if (ask == DtcAsk::LIGHT) {
    if (!elmMode01Request(PID_MONITOR_STATUS, cmd, sizeof cmd, RESPONSES_HINT)) return;
    bool got = askCar(cmd, b, REPLY_MS);
    bool on = false;
    uint8_t count = 0;
    ElmStatus st = got ? elmParseMil(elmReplyText(b), on, count) : ElmStatus::BAD_FORMAT;
    uint32_t done = millis();
    dtcWatchOnLight(dtcW, st, on, count, done);
    if (st == ElmStatus::OK) {
      portENTER_CRITICAL(&snapMux);
      dtcState.lightKnown = true;
      dtcState.lightOn = on;
      dtcState.carCount = count;
      dtcState.lightAtMs = done;
      portEXIT_CRITICAL(&snapMux);
    }
    return;
  }
  uint8_t mode = (ask == DtcAsk::STORED) ? DTC_MODE_STORED : DTC_MODE_PENDING;
  if (!dtcRequest(mode, cmd, sizeof cmd)) return;
  bool got = askCar(cmd, b, DTC_REPLY_MS);
  DtcList list;
  ElmStatus st = got ? dtcParse(elmReplyText(b), mode, list) : ElmStatus::BAD_FORMAT;
  uint32_t done = millis();
  DtcReport rep;
  bool report = dtcWatchOnCodes(dtcW, mode, st, list, done, rep);
  if (st == ElmStatus::OK) {
    portENTER_CRITICAL(&snapMux);
    if (mode == DTC_MODE_STORED) { dtcState.stored = list; dtcState.storedKnown = true; }
    else                         { dtcState.pending = list; dtcState.pendingKnown = true; }
    portEXIT_CRITICAL(&snapMux);
  }
  if (report && dtcQueue) {
    ElmDtcItem it;
    it.tMs = done;
    it.rep = rep;
    if (xQueueSend(dtcQueue, &it, 0) != pdTRUE) queueDrops++;
  }
  if (mode == DTC_MODE_STORED && st == ElmStatus::OK && freezeNeeded(freezeTrig, list)) runFreeze();   // a stored code: read its snapshot
}

static ElmLink linkFor(PollMode m) {
  switch (m) {
    case PollMode::NORMAL:  return ElmLink::LIVE;
    case PollMode::KEY_OFF: return ElmLink::KEY_OFF;
    default:                return ElmLink::DOWN;
  }
}

// ---------- the task ----------

static void elmTask(void*) {
  pollInit(elmPoll, 0);
  bool everConnected = false;
  bool carAnsweredLast = false;
  bool probeDone = false;
  bool dtcArmed = false;                               // the code watcher has been started for this connection / key-on
  PollMode lastMode = PollMode::DOWN;

  pollOnLinkLost(elmPoll, millis());
  elmPoll.retryAtMs = millis();                       // first connection attempt right away
  setLink(ElmLink::CONNECTING);

  for (;;) {
    uint32_t now = millis();

    if (fakeScenario != fakeApplied) {                 // the bench switch moved: start the code watcher over
      fakeApplied = fakeScenario;
      dtcArmed = false;
      portENTER_CRITICAL(&snapMux);
      dtcState = ElmDtcState();                        // the screen forgets the last answers
      portEXIT_CRITICAL(&snapMux);
    }
    if (fakeApplied) {                                 // bench only: canned replies instead of the car
      if (!dtcArmed) {
        dtcWatchStart(dtcW, now);
        freezeTriggerReset(freezeTrig);
        dtcArmed = true;
      }
      DtcAsk ask = dtcWatchNext(dtcW, now);
      if (ask != DtcAsk::NOTHING) runDtcAsk(ask);
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    if (elmPoll.mode == PollMode::DOWN) {
      if (pollReconnectDue(elmPoll, now)) {
        setLink(ElmLink::CONNECTING);
        Serial.println("ELM: connecting...");
        bool ok = connectAndInit();
        pollOnReconnect(elmPoll, ok, millis());
        if (ok) {
          everConnected = true;
          carAnsweredLast = false;                 // the first PID request may wait for the protocol search
          lastMode = PollMode::NORMAL;
          setLink(ElmLink::LIVE);
          Serial.println("ELM: connected");
        } else {
          setLink(everConnected ? ElmLink::DOWN : ElmLink::OFF);
          Serial.printf("ELM: connect failed, retry in %lu ms\n", (unsigned long)elmPoll.backoffMs);
        }
      } else {
        vTaskDelay(pdMS_TO_TICKS(100));
      }
      continue;
    }

    if (!SerialBT.connected()) {                   // the adapter dropped the link
      pollOnLinkLost(elmPoll, now);
      setLink(ElmLink::DOWN);
      Serial.println("ELM: link lost");
      continue;
    }

    if (elmPoll.mode != PollMode::NORMAL || !carAnsweredLast) {
      dtcArmed = false;                            // key off, link down or the car not answering yet: start over next time
    } else {
      if (!dtcArmed) {                             // the car just started answering: read the light and the codes now
        dtcWatchStart(dtcW, now);
        freezeTriggerReset(freezeTrig);            // each key-on reads the snapshot once if a stored code is there
        portENTER_CRITICAL(&snapMux);
        dtcState = ElmDtcState();                  // nothing is known about this key-on yet
        portEXIT_CRITICAL(&snapMux);
        dtcArmed = true;
      }
      DtcAsk ask = dtcWatchNext(dtcW, now);
      if (ask != DtcAsk::NOTHING) { runDtcAsk(ask); continue; }
    }

    PollRequest req;
    if (!pollNext(elmPoll, now, req)) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }

    Result r = doRequest(req, carAnsweredLast);
    uint32_t done = millis();
    if (req.kind == PollKind::PID) carAnsweredLast = (r.status == ElmStatus::OK);
    bool probeNow = !probeDone && req.kind == PollKind::PID && r.status == ElmStatus::OK;

    PollLog log;
    pollOnResult(elmPoll, r.status, done, log);
    if (r.status == ElmStatus::OK) storeValue(req.pid, r.value, done);

    if (log.log) queueLog(done, log.pid, log.status, r.raw, r.n);

    if (probeNow) { probeDone = true; probeSupportedPids(); }

    if (elmPoll.mode != lastMode) {
      lastMode = elmPoll.mode;
      if (elmPoll.mode == PollMode::KEY_OFF) Serial.println("ELM: car stopped answering (key off)");
      else if (elmPoll.mode == PollMode::NORMAL) Serial.println("ELM: car answering again");
      if (elmPoll.mode != PollMode::DOWN) setLink(linkFor(elmPoll.mode));
    }
  }
}

static TaskHandle_t elmTaskHandle = nullptr;
uint32_t elmStackFreeBytes() {
  return elmTaskHandle ? (uint32_t)uxTaskGetStackHighWaterMark(elmTaskHandle) : 0;   // ESP32 reports bytes
}

void elmStart() {
  if (logQueue) return;
  logQueue = xQueueCreate(64, sizeof(ElmLogItem));
  dtcQueue = xQueueCreate(4, sizeof(ElmDtcItem));
  freezeQueue = xQueueCreate(2, sizeof(ElmFreezeItem));
  xTaskCreatePinnedToCore(elmTask, "elm", 8192, nullptr, 1, &elmTaskHandle, 0);   // core 0, next to the Bluetooth stack
}
