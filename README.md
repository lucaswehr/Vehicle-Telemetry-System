
# Car Health Monitor and Drive Logger

[![CI](https://github.com/lucaswehr/Vehicle-Telemetry-System/actions/workflows/ci.yml/badge.svg)](https://github.com/lucaswehr/Vehicle-Telemetry-System/actions/workflows/ci.yml)

<img width="1855" height="792" alt="image" src="https://github.com/user-attachments/assets/c74ef5e6-cedd-4533-9bcc-bdffe05aeea5" />
<img width="350" height="450" alt="IMG_4505" src="https://github.com/user-attachments/assets/0b23dbd7-cf52-4ff6-b0e8-a3b97ab212bd" />



An ESP32-based device for a 2001 Ford Taurus that reads GPS and engine data, logs it reliably, and shows the useful parts on a small display. The product is the car monitor, but the point of the project is the firmware engineering underneath it.

Hardware: ESP32 DevKit V1, NEO-7M GPS, ELM327 Bluetooth OBD-II adapter, microSD module, 3.5" ST7796 display with FT6336U touch. An MPU6050 IMU is not wired and is not a priority: I will add it after all the other phases are done.

Rule for this README: a feature is only marked done once it works, and every phase ends with measured results.

## Status

| Phase | Status | Where it stands |
|---|---|---|
| 1. Sensors and the ELM327 check | Done | ELM327 talks to the Taurus and GPS works. IMU is last (see below). |
| 2. Drivers and parsing | Done | NMEA parser with checksums, GPS at 5 Hz. |
| 3. Task architecture | In progress | OBD-II runs in its own task. SD card work now runs in its own task too (written and checked in a host simulation, not yet run in the car); the rest runs in one loop. Timing measured on the old design. |
| 4. Logging and log format | Done (core) | Binary format with CRC, SD logging, Python parser, web trip viewer. |
| 5. Events and trip data | Partly done | Pre-roll buffer, trip start trigger, fuel estimate. IMU events come last. |
| 6. Fault handling | Partly done | Task watchdog, reset reason, SD removal tested. More fault tests to do. |
| 7. Replay mode | To do | Not started. |
| 8. ELM327 engine data | Done (core) | Live OBD-II readings with reconnect. Check engine light and trouble codes are read, logged and shown on a CODES page, with a freeze frame (the engine's readings when a code was stored) logged: written and unit-tested, not yet verified in the car. Clearing codes and extra readings to do. |
| 9. Display | Done (core) | Five pages, touch navigation. Auto-dim to do. |
| 10. Power and parked-drain alarm | On hold | The power socket stays on when parked, so the device may drain the battery. WiFi alerts hit 5 GHz-only WiFi at one home and unknown range from the car, and cellular costs money. Feasibility not settled. |
| 11. Install and final testing | In progress | Real drives logged. More trips needed. |
| 12. Write-up | In progress | Measured results below. Diagram, wiring and format spec to do. |
| 13. ML analysis | Planned | Airflow-based fuel meter and trip summaries from logged drives. Nothing trained yet. |

## What works today

**Logging.** Every record goes into a binary log on the SD card: header, sequence number, timestamp, payload, and CRC-16. Record types are GPS, OBD-II readings, boot (with reset reason), health, a once-a-second performance record, trouble-code reports (the check engine light plus the stored and pending codes, written at the start of each trip and whenever they change), and freeze frames (what the engine was doing when a stored code was set, read once per new code). A pre-roll ring buffer keeps the moments before a trip starts, and a trip file only opens when the GPS has a fix and the car is moving over 5 mph. Data is written in 512-byte blocks flushed once a second, and the open trip file is closed and reopened every 5 seconds so the card records its name and size. (That second part was added after a real failure: on Dec 21 a power cut left two full trips on the card with no file entries, so Windows showed nothing. See Known limitations.) The SD card handling has explicit states (unmounted, armed, logging, full) with retry backoff and automatic cleanup of the oldest trips when space runs low.

**Engine data.** The ELM327 connects over Classic Bluetooth in its own FreeRTOS task. It reads coolant temperature, RPM, speed, engine load, fuel trims, manifold pressure, intake air temperature, throttle, airflow (MAF), and battery voltage, reconnects with backoff, and detects when the car is switched off. It also reads the check engine light every 10 seconds and the stored and pending trouble codes at key-on and whenever the light or the car's code count changes. A failed read is never treated as "no codes". This part passes its unit tests but has not been verified on the Taurus yet.

**Display.** Five pages (Drive, Location, System, Fuel, Codes) with touch navigation. The Codes page lists stored and pending codes with a short description, and a red CEL marker appears in the footer while the check engine light is on. Any value that is stale or missing shows `--`, never a made-up 0. The System page shows GPS and OBD-II link status, SD state, uptime, and the reason for the last reboot.

**Tools.** `firmware/Car-Monitor/tools/read_trip.py` parses a trip, checks every CRC and sequence number, and reports the performance records. `trip_viewer.html` is a browser viewer for the same logs, including a trouble-code card.

**Testing.** The logic lives in small libraries under `lib/` with no hardware dependencies, covered by 18 Unity test suites that run on the PC (`pio test -e native`). GitHub Actions runs those tests and builds the firmware on every push. On the bench, pressing `f` in the serial monitor cycles through pretend cars (check engine light on with stored and pending codes and a freeze frame, pending only, no codes, many codes, no answer) so the CODES page, the CEL marker and the logging can be checked without a real fault. The canned replies go through the real parsers, logger and screen; real OBD polling is paused until `f` is pressed back to off.

## Measured results

From a real drive on Dec 5 (14 min 46 s, 7.9 miles):

| Metric | Result |
|---|---|
| Records logged | 15,841 |
| CRC failures / missing records / stalls | 0 / 0 / 0 |
| Worst loop pass | 255.8 ms |
| Worst SD flush | 68 ms |
| Worst display redraw | 139 ms |
| GPS poll, worst | 7.4 ms |
| GPS receive buffer peak | 245 of 1024 bytes |
| Lowest free RAM | 78 KB |
| Free stack, main loop / OBD-II task | 5,344 B / 6,036 B |
| OBD-II readings | 14.9 per second |
| Best GPS satellite count | 6 |

Earlier bench results, including pulling the SD card mid-trip, are in `firmware/Car-Monitor/docs/baseline_results.md`.

## How this is built and checked

I build this with an AI assistant (Claude) and treat everything it writes as unverified until it passes checks I can see. What I do, and what I do not do:

**How I direct it.** I set the rules before it touches code, and they hold for every change: it explains what it is about to add before it adds it; hardware-independent logic goes in `lib/` with a native unit test; the baseline `esp32dev` build stays untouched; status in this README is only marked done once it works on the car; and I make all git commits myself. I also decide the design questions (for example, trouble codes are logged for later and shown on the screen, but freeze frames are logging-only).

**How I verify it, in layers.**
1. **Unit tests.** 351 Unity tests in 18 suites run on the PC with `pio test -e native`. Parsers, the log format, the SD state machine, the trip trigger, the trouble-code decoder and the screen model are all tested without hardware.
2. **CI.** GitHub Actions runs those tests and builds both firmware environments on every push to `main` and every pull request, on a clean machine with the platform version pinned.
3. **Bench tests.** The `f` key plays pretend cars through the real parsers, logger and screen. Earlier bench results, including pulling the SD card mid-trip, are in `firmware/Car-Monitor/docs/baseline_results.md`.
4. **Real drives.** I measure loop timing, flush times, memory and data quality from actual trips, and check each trip with `tools/read_trip.py` (CRC failures, missing records, logging stalls).
5. **Deployment.** The trip viewer is a single HTML page. A workflow publishes it to GitHub Pages when it changes on `main`.

**Where this caught real problems.**
- CI failed on a unit test that used `snprintf` without including `<stdio.h>`. My local compile had hidden it; a clean machine did not.
- Dec 21: after a 2-hour drive the SD card showed no trip. The data was on the card but the trip file's directory entry was never saved. I recovered both trips with `chkdsk`, confirmed them with the parser, and changed the logger to close and reopen the file every 5 seconds. That fix is tested against a simulated card, not yet in the car.

Code that has only passed the PC tests is described as such in the status table and in Known limitations, not as working.

## Known limitations

- There is no motion or event detection yet: the IMU is not wired and is the last thing on the list.
- On Dec 22 to 23, 4 of 10 trips had long stretches with no GPS fix, and there were brownout and watchdog resets. In the no-fix stretches the module reported about 0 satellites (7 to 8 when fixed), while the OBD-II adapter voltage stayed at 12.3 to 14.4 V (about 10 V when cranking), so the car's battery was fine. I replaced the wire from the ESP32's 3V3 pin to the GPS VCC pin and replaced the micro-USB cable with a newer one, and the fix worked on the car. Two drives on Dec 26 after the fix (about 9.5 and 8 minutes, 2.8 and 3.0 miles): no brownout or watchdog resets (the only boot record in each file is the normal power-on), no sequence gaps or CRC failures, and adapter voltage 13.1 to 14.4 V. GPS: trip 2 had no no-fix records at all (6 to 9 satellites). Trip 1 had 171 no-fix records out of 2868 (6%), the longest stretch 8.5 s, mostly near 0 satellites, and its best was 6 satellites. Before the fix, trips had stretches of 900 or more records (about 45 s) and one in three records could be no-fix. Two drives is a small sample, so I am calling this "looks fixed" and will count it as confirmed after more trips.
- SD trip files were not being listed after a power cut (Dec 21, two trips, data recovered with `chkdsk`). The logger now closes and reopens the file every 5 seconds to prevent it. This is tested in simulation but not yet confirmed on a real drive.
- The fuel economy figure is an estimate from the airflow sensor and is not calibrated against a real fill-up.
- The car does not report fuel tank level over OBD-II, so the fuel page cannot show it.
- The OBD-II task is not covered by the watchdog yet.
- One logger update took 222.7 ms during the Dec 5 drive and I have not found the cause.
- The SD card was stalling the main loop. Opening a trip file or flushing could take hundreds of milliseconds, and while the loop waited it could not read the GPS. On Dec 23 trip 1, opening the file took 1,072 ms, the GPS receive buffer reached 783 of 1,024 bytes (76%) and about 1.2 s of GPS positions arrived as one catch-up. On Dec 22 and 23, three trips had 3 to 8 seconds in a row of flushes near 350 ms. I do not know why the card does this (card housekeeping is a guess). Every trip still had zero CRC failures and zero dropped records, so no data was lost, but the margin was thinner than the Dec 5 table below suggests. Changes made on Dec 29: the GPS receive buffer is now 4,096 bytes, and all SD card work moved into its own task fed by an 8 KB queue. Both are written and tested in a host simulation with a fake slow card, but **not yet run in the car**, so the stall is not counted as fixed until trips show it (see Phase 3 below). Trips recorded before this change used the 1,024-byte buffer, so `read_trip.py` needs `--gps-buffer 4096` to show the right percentage for new ones.

## To do next

The phases below are not finished, so their original goals are kept. Parts that are already done are described above.

### Last: the IMU (Phase 1, 2 and the event part of 5)

Not a priority. I will do this after all the other phases are done.

- Wire the MPU6050, find its address with an I2C scanner, and print raw acceleration and rotation.
- Read the registers from the datasheet, convert to real units, and calibrate gyro bias.
- Filter the data so tilt and acceleration are stable.
- Then detect hard braking, hard acceleration, bumps and stops, with GPS location.

**Done when:** Tilt and acceleration print as clean numbers, and a hard stop in a parking lot shows up as a logged event with the right time and place.

### Finish Phase 3: Task architecture

- The SD card runs in its own task (`src/logger.cpp`). The main loop encodes records and pushes them into a ring buffer (`lib/recring`, 8 KB, about 15 s of data); the SD task is the only code that touches the card (mount, open, write, flush, close, delete old trips, `boot.log`). The ring is unit-tested natively, including a two-thread test. A host simulation with a fake card checks the whole logger: with every write and open taking 700 ms, the old logger froze the main loop for up to 4.2 s and the new one never waited more than 0.1 ms with nothing lost; a 25 s card freeze filled the queue, the main loop still never waited, and every record was either in the file or counted as dropped.
- Still to do: run it in the car and compare against the Dec 22, 23 and 26 trips. Compare the longest main-loop pass, the time spent opening the file, the GPS buffer peak (now out of 4,096), the new SD queue peak (printed once a second as "sd queue peak"), SD task stack free, and free heap (the queue and the task stack take about 16 KB of RAM, so expect it to drop from about 75 KB to about 59 KB). Also pull the card mid-trip and plug it back in, and check the SD task does not trip the watchdog.
- The watchdog only watches `loop()`, and `loop()` no longer waits on the card, so a slow card cannot trip it, but a hung SD task would no longer cause a restart either. To cover that, the SD task writes a heartbeat (the time of its latest pass) and `loop()` stops resetting the watchdog if the heartbeat is more than 30 s old, so the chip restarts about 10 s later and logging resumes in a new file. 30 s is longer than the queue's 15 s cushion and 27 times the worst stall measured. The stale-heartbeat rule is `lib/liveness` with native tests (including clock wraparound and a heartbeat stored a moment after the clock was read); the host simulation checks that a slow card stays "alive" and a hung task goes stale. Not yet run on the chip.
- Only add more tasks where the measurements show a benefit. Display and GPS stay in the loop for now.

**Done when:** I can show before and after jitter numbers for the SD task, from real trips.

### Finish Phase 4: Power-cut test

- Pull the power mid-run and confirm every record except the last second or so is still readable.

**Done when:** The recovered log passes the CRC and sequence check.

### Finish Phase 5: Trip Data

- Compute trip summaries from the logs (distance, time, average and top speed, estimated fuel use).
- Hard braking, hard acceleration and bump detection wait for the IMU, which comes last. GPS speed changes could stand in for hard braking and acceleration until then.

**Done when:** Every trip shows a summary I can check against the log.

### Finish Phase 6: Fault Handling

- Add the OBD-II task to the watchdog.
- Add brownout handling. The Dec 22 to 23 resets stopped after the cable and wire fix, so confirm that over more trips.
- Run fault-injection tests for a dead sensor, a corrupted record, and an unplugged adapter, and list the results here.

**Done when:** Every injected fault is detected, logged, and recovered from.

### Phase 7: Replay Mode

**Goal:** Develop and test without the car.

- Make the firmware read recorded logs in place of live sensors.
- Use the real drives already recorded to build and test against.

**Done when:** The full system runs at my desk from a recorded drive, with the same output as the live run.

### Finish Phase 8: Check the code reading, clearing codes, extra PIDs

- Check the code reading and the freeze frame on the real car and fix whatever the Taurus answers differently from my test data.
- Clear codes (mode 04) only behind a long-press confirmation, and log the codes before erasing them.
- Add the remaining useful readings the Taurus supports (fuel system status, O2 sensor voltages, timing advance).

**Done when:** A real check engine light or pending code shows up on the dashboard and in a trip file (with its freeze frame, if the car supports one), and the extra readings are logged.

### Finish Phase 9: Display

- Dim the screen automatically at night.

**Done when:** The screen is comfortable to read in a dark car.

### Phase 10: Power and Parked-Drain Alarm (on hold)

**Goal:** Warn me before the battery strands me. On hold because it may not be feasible.

What I have found so far:

- **The car's power socket stays on with the key off** (tested). So the device keeps running when parked and could itself drain the battery. I have not yet measured how much current it draws or whether it ever goes to sleep.
- **WiFi alerts have two problems.** The ESP32 only works on 2.4 GHz, and one of my homes has a 5 GHz-only network, so it cannot join it. And I do not know if the signal from inside the wooden box in the car reaches the router at home. Untested.
- **Cellular is the only way to get alerts away from home, and it costs money.** About $40 to $50 for the module plus roughly $1 a month for a SIM, and coverage depends on the carrier's LTE-M network. That is a lot for one alert.
- **Cheapest option:** log the parked voltage and show a warning on the screen at the next start. No network is needed, but it does not warn me while I am away from the car.

Ideas if I come back to it:

- Put the ESP32 into deep sleep when the car is off, wake about once a minute to read the voltage, and keep the readings in RTC memory.
- Measure idle current with a multimeter in series, before and after. Check the ELM327 adapter too, since it also stays powered.
- Test the home WiFi range from the car, and whether the router has a 2.4 GHz band I can turn on.

**Done when:** I decide whether to keep it. If I keep it, I have a before and after idle current number.

### Finish Phase 11: Install and Final Testing

- Build the box (plywood, hangs from a vent phone holder) and mount it so nothing moves. The 3D design has a screen window, the GPS in a top plate, and panel-mount USB and microSD extensions in the bottom so the ports are flush. Not built yet, and all board and hole sizes in the model are guesses until I measure the real boards.
- Test the GPS under the plywood top plate with scrap wood first.
- Optional: a button to flip display pages (wired on the box, or a 433 MHz remote). Not decided.
- Confirm over more trips that the no-fix stretches and resets stay gone, and test the GPS in its final position.
- Calibrate the fuel estimate with a real fill-up.
- Drive more, collect logs, and fix what breaks.

Here's a 3D design that Claude made:

<img width="264" height="312" alt="image" src="https://github.com/user-attachments/assets/52c89949-4c27-4d25-a3b9-4269f3e23b0e" />
<img width="264" height="312" alt="image" src="https://github.com/user-attachments/assets/c12d69d4-2e1b-46f6-b72c-58dcafe16d21" />



**Done when:** It runs through many real trips without losing data.

### Finish Phase 12: Write-Up

- Add an architecture diagram, wiring notes, and the log format spec.
- Add a bug log of what broke and how I fixed it.

**Done when:** Someone who has never seen the project can understand what I built and trust the numbers.

### Phase 13: ML Analysis (Planned)

**Goal:** Use the logged drives to build a fuel meter, and check honestly whether a model beats a simple baseline.

Why airflow: the car does not report fuel use, but the airflow sensor (MAF, in grams per second) divided by 14.7 is a good estimate of fuel burned. So airflow stands in for fuel.

Data: airflow is only logged from Dec 3 onward. As of Dec 23 that is about 5.8 hours across about 16 trips (counted from the card backups; the script will report the exact number). Earlier trips have no airflow and are not usable.

- Write a script that loads every trip with the existing parser into one table, one row per second (speed, RPM, throttle, engine load, coolant temperature, airflow).
- Predict airflow from speed, RPM, throttle and coolant temperature, plus acceleration and lag features. Run it with and without engine load, since engine load is calculated from airflow and would leak the answer.
- Baselines first (the mean, then linear regression), then a small model (gradient boosting, or a small PyTorch network). Test by holding out one whole trip at a time, not random rows.
- Convert to fuel per trip, report the trip-level error range, and calibrate with real fill-ups.
- Keep the simpler model if the bigger one does not beat it.
- After that: a warm-up check (does the engine warm up like it did before?) and spotting airflow readings that differ from the prediction. Not before the fuel meter works.

**Done when:** A table in this README compares the baselines and the model on trips it has never seen, with the number of hours used and the trip-level fuel error.

## Skills This Project Is Meant to Build

C/C++ on a microcontroller, UART, SPI, and I2C, FreeRTOS tasks and queues, binary protocol and file format design, fault handling and watchdogs, Bluetooth client work, unit testing and CI, test tooling in Python, and data analysis with machine learning (planned).
