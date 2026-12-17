
# Car Health Monitor and Drive Logger

[![CI](https://github.com/lucaswehr/Vehicle-Telemetry-System/actions/workflows/ci.yml/badge.svg)](https://github.com/lucaswehr/Vehicle-Telemetry-System/actions/workflows/ci.yml)

<img width="1855" height="792" alt="image" src="https://github.com/user-attachments/assets/c74ef5e6-cedd-4533-9bcc-bdffe05aeea5" />
<img width="350" height="450" alt="IMG_4505" src="https://github.com/user-attachments/assets/0b23dbd7-cf52-4ff6-b0e8-a3b97ab212bd" />



An ESP32-based device for a 2001 Ford Taurus that reads GPS and engine data, logs it reliably, and shows the useful parts on a small display. The product is the car monitor, but the point of the project is the firmware engineering underneath it.

Hardware: ESP32 DevKit V1, NEO-7M GPS, ELM327 Bluetooth OBD-II adapter, microSD module, 3.5" ST7796 display with FT6336U touch. An MPU6050 IMU is planned but not wired yet.

Rule for this README: a feature is only marked done once it works, and every phase ends with measured results.

## Status

| Phase | Status | Where it stands |
|---|---|---|
| 1. Sensors and the ELM327 check | Mostly done | ELM327 talks to the Taurus, GPS works. IMU not wired. |
| 2. Drivers and parsing | Mostly done | NMEA parser with checksums, GPS at 5 Hz. IMU drivers to do. |
| 3. Task architecture | Partly done | OBD-II runs in its own task; the rest runs in one loop. Timing measured. |
| 4. Logging and log format | Done (core) | Binary format with CRC, SD logging, Python parser, web trip viewer. |
| 5. Events and trip data | Partly done | Pre-roll buffer, trip start trigger, fuel estimate. IMU events to do. |
| 6. Fault handling | Partly done | Task watchdog, reset reason, SD removal tested. More fault tests to do. |
| 7. Replay mode | To do | Not started. |
| 8. ELM327 engine data | Done (core) | Live OBD-II readings with reconnect. Check engine light and trouble codes are read, logged and shown on a CODES page, with a freeze frame (the engine's readings when a code was stored) logged: written and unit-tested, not yet verified in the car. Clearing codes and extra readings to do. |
| 9. Display | Done (core) | Five pages, touch navigation. Auto-dim to do. |
| 10. Power and parked-drain alarm | To do | Not started. |
| 11. Install and final testing | In progress | Real drives logged. More trips needed. |
| 12. Write-up | In progress | Measured results below. Diagram, wiring and format spec to do. |
| 13. ML analysis | In progress | Planned: a fuel-use model trained on logged trips. |

## What works today

**Logging.** Every record goes into a binary log on the SD card: header, sequence number, timestamp, payload, and CRC-16. Record types are GPS, OBD-II readings, boot (with reset reason), health, a once-a-second performance record, trouble-code reports (the check engine light plus the stored and pending codes, written at the start of each trip and whenever they change), and freeze frames (what the engine was doing when a stored code was set, read once per new code). A pre-roll ring buffer keeps the moments before a trip starts, and a trip file only opens when the GPS has a fix and the car is moving over 5 mph. Data is written in 512-byte blocks flushed once a second, so a power cut loses seconds, not a trip. The SD card handling has explicit states (unmounted, armed, logging, full) with retry backoff and automatic cleanup of the oldest trips when space runs low.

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

## Known limitations

- The IMU is not wired, so there is no motion or event detection yet.
- The fuel economy figure is an estimate from the airflow sensor and is not calibrated against a real fill-up.
- The car does not report fuel tank level over OBD-II, so the fuel page cannot show it.
- The OBD-II task is not covered by the watchdog yet.
- One logger update took 222.7 ms during the Dec 5 drive and I have not found the cause.
- GPS reception is limited by the antenna position (6 satellites at best).

## To do next

The phases below are not finished, so their original goals are kept. Parts that are already done are described above.

### Finish Phase 1 and 2: the IMU

- Wire the MPU6050, find its address with an I2C scanner, and print raw acceleration and rotation.
- Read the registers from the datasheet, convert to real units, and calibrate gyro bias.
- Filter the data so tilt and acceleration are stable.

**Done when:** Tilt and acceleration print as clean numbers.

### Finish Phase 3: Task architecture

- Measure whether splitting the remaining modules into their own tasks actually helps. The Dec 5 numbers do not justify it yet.
- Only add tasks and queues where the measurements show a benefit.

**Done when:** I can show before and after jitter numbers for any change.

### Finish Phase 4: Power-cut test

- Pull the power mid-run and confirm every record except the last second or so is still readable.

**Done when:** The recovered log passes the CRC and sequence check.

### Finish Phase 5: Events and Trip Data

- Detect hard braking, hard acceleration, bumps, and stops from filtered IMU data, with GPS location.
- Compute a smoothness score, plus 0 to 60 time (only on a closed course).

**Done when:** A hard stop in a parking lot shows up as a logged event with the right time and place.

### Finish Phase 6: Fault Handling

- Add the OBD-II task to the watchdog.
- Add brownout handling.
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

### Phase 10: Power and Parked-Drain Alarm

**Goal:** Warn me before the battery strands me, with a measured idle current.

- Track battery voltage and trend, ignoring the first 15 to 30 minutes after shutoff.
- Alert on low voltage or a steady parked drain.
- Add deep sleep that wakes about once a minute, and store readings in RTC memory.
- Measure idle current with a multimeter, then reduce it.
- Optional hardware: pigtail plug, fuse, buck converter, and a voltage divider for direct measurement.

**Done when:** I have a before and after idle current number, and the alarm fires in a bench test.

### Finish Phase 11: Install and Final Testing

- Mount the device so nothing moves, with the GPS antenna against the windshield.
- Calibrate the fuel estimate with a real fill-up.
- Drive more, collect logs, and fix what breaks.

**Done when:** It runs through many real trips without losing data.

### Finish Phase 12: Write-Up

- Add an architecture diagram, wiring notes, and the log format spec.
- Add a bug log of what broke and how I fixed it.

**Done when:** Someone who has never seen the project can understand what I built and trust the numbers.

### Phase 13: ML Analysis (In Progress)

**Goal:** Use the logged drives to train a small model, and check honestly whether it beats a simple baseline.

- Write a script that loads every trip with the existing parser into one table, one row per second (speed, RPM, throttle, engine load, coolant temperature, airflow).
- Predict fuel use from the readings that do not include the airflow sensor, so the model has something real to learn.
- Train a baseline first (linear regression), then a small PyTorch network. Split the data by whole trips, not by random rows, so the test is honest.
- Report the error of both, and keep the simpler model if the network does not beat it.
- Later, once the IMU is wired, add driving-behavior features and try spotting unusual engine readings.

**Done when:** A table in this README compares the baseline and the network on trips the model has never seen, and states how many hours of driving were used.

## Skills This Project Is Meant to Build

C/C++ on a microcontroller, UART, SPI, and I2C, FreeRTOS tasks and queues, binary protocol and file format design, fault handling and watchdogs, Bluetooth client work, unit testing and CI, test tooling in Python, and data analysis with machine learning in PyTorch (planned).
