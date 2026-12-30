#!/usr/bin/env python3
"""Read a TLOG trip file written by the ESP32 logger and print a health + trip summary.

Format (little-endian):
  file header : 'TLOG' + version byte                              (5 bytes)
  record      : magic 0xA5, type, len, seq(u32), tMs(u32), payload, crc16(u16)
  GPS payload : latE7(i32) lonE7(i32) speedCentiMph(u16) altDeciM(i16)
                headingDeci(u16) sats(u8) status(u8) utcMs(u32)    (20 bytes)
  OBD payload : pid(u8) status(u8) nbytes(u8) raw[4]               (7 bytes)
  boot payload: reason(u8), an ESP32 esp_reset_reason() value        (1 byte, type 4)
  health payload: maxLoopUs, maxFlushUs, maxDisplayUs, dropped, queueDrops, freeHeap (6 x u32, 24 bytes, type 5;
                  written once a second: worst timings of that second and counters since boot)
  perf payload: maxGpsUs, maxLoggerUs, maxDashUs, gpsRxPeak, loopStackFree, elmStackFree (6 x u32, 24 bytes, type 6;
                written once a second: where the loop spends its time, GPS buffer peak, least free stack bytes)
  CRC         : CRC-16/CCITT-FALSE over magic..payload
GPS status byte: 0 = LINK_LOST, 1 = NO_FIX, 2 = OK (trustworthy position)
OBD status byte: 0 = OK, 1 = NO_DATA, 2 = ERROR. Only OK records carry data; the raw bytes are
exactly what the car sent, and are converted to units here (see OBD_PIDS).
"""
import argparse
import math
import struct
import sys

MAGIC = 0xA5
HEADER_LEN = 11
MAX_PAYLOAD = 64
REC_GPS = 1
REC_ELM = 3
REC_BOOT = 4
REC_HEALTH = 5
REC_PERF = 6
REC_DTC = 7
REC_FREEZE = 8
GPS_RX_BUFFER = 1024    # size of the firmware's GPS serial buffer (gps.h), to judge gps_rx_peak against. 1024 up to Dec 28, 4096 after: see --gps-buffer
HEALTH_FMT = "<6I"
HEALTH_LEN = struct.calcsize(HEALTH_FMT)  # 24
HEALTH_KEYS = ("loop_us", "flush_us", "display_us", "dropped", "queue_drops", "free_heap")
PERF_FMT = "<6I"
PERF_LEN = struct.calcsize(PERF_FMT)  # 24
PERF_KEYS = ("gps_us", "logger_us", "dash_us", "gps_rx_peak", "loop_stack_free", "elm_stack_free")
DTC_HEAD_LEN = 3                                     # trouble code record: mode, light state, count; then 2 bytes per code
DTC_MAX_CODES = 16
DTC_MODES = {0x03: "stored", 0x07: "pending", 0x0A: "permanent"}
DTC_LIGHTS = {0: "off", 1: "ON", 2: "unknown"}
FREEZE_HEAD_LEN = 3                                   # freeze frame record: trouble code (2, big-endian), item count
FREEZE_MAX_ITEMS = 10
FUEL_SYSTEM_STATUS = {1: "open loop (engine cold)", 2: "closed loop", 4: "open loop (load or deceleration)",
                      8: "open loop (fault)", 16: "closed loop (sensor fault)"}
MIN_MOVING_MPH = 5.0  # below this, GPS speed/position noise dominates
GPS_FMT = "<iiHhHBBI"
GPS_LEN = struct.calcsize(GPS_FMT)  # 20
ELM_FMT = "<BBB4s"
ELM_LEN = struct.calcsize(ELM_FMT)  # 7
ELM_OK, ELM_NO_DATA, ELM_ERROR = 0, 1, 2
PID_ADAPTER_VOLTAGE = 0xF0
# PIDs 00/20/40/60 are not readings: each answers with a 32-bit "which PIDs do you support" list.
SUPPORT_PIDS = (0x00, 0x20, 0x40, 0x60)
BOOT_REASONS = {0: "unknown", 1: "power-on", 2: "reset button", 3: "software restart", 4: "crash",
                5: "interrupt watchdog", 6: "task watchdog", 7: "watchdog", 8: "deep sleep wake",
                9: "brownout", 10: "SDIO reset"}

# pid: (name, unit, minimum data bytes, formula(raw bytes) -> value). Mirrors lib/elm_parse.
OBD_PIDS = {
    0x04: ("engine load",     "%",    1, lambda r: r[0] * 100 / 255),
    0x05: ("coolant temp",    "C",    1, lambda r: r[0] - 40),
    0x06: ("short fuel trim", "%",    1, lambda r: (r[0] - 128) * 100 / 128),
    0x07: ("long fuel trim",  "%",    1, lambda r: (r[0] - 128) * 100 / 128),
    0x0B: ("intake MAP",      "kPa",  1, lambda r: r[0]),
    0x0C: ("RPM",             "rpm",  2, lambda r: (r[0] * 256 + r[1]) / 4),
    0x0D: ("vehicle speed",   "km/h", 1, lambda r: r[0]),
    0x0E: ("timing advance",  "deg",  1, lambda r: r[0] / 2 - 64),
    0x0F: ("intake air temp", "C",    1, lambda r: r[0] - 40),
    0x10: ("MAF",             "g/s",  2, lambda r: (r[0] * 256 + r[1]) / 100),
    0x11: ("throttle",        "%",    1, lambda r: r[0] * 100 / 255),
    0x42: ("ECU voltage",     "V",    2, lambda r: (r[0] * 256 + r[1]) / 1000),
    PID_ADAPTER_VOLTAGE: ("adapter voltage", "V", 2, lambda r: (r[0] * 256 + r[1]) / 1000),
}
ELM_STATUS_NAMES = {ELM_OK: "OK", ELM_NO_DATA: "NO_DATA", ELM_ERROR: "ERROR"}


def obd_value(pid, status, raw):
    """Converted reading, or None when the record has no usable data (never 0 for NO DATA)."""
    if status != ELM_OK or pid not in OBD_PIDS:
        return None
    name, unit, need, fn = OBD_PIDS[pid]
    if len(raw) < need:
        return None
    return fn(raw)


def obd_name(pid):
    return OBD_PIDS[pid][0] if pid in OBD_PIDS else f"PID {pid:02X}"


def obd_unit(pid):
    return OBD_PIDS[pid][1] if pid in OBD_PIDS else ""


def dtc_text(code):
    """0x0301 -> "P0301". The top two bits pick the system, the next two say generic or maker-specific."""
    a, b = code >> 8, code & 0xFF
    return "PCBU"[a >> 6] + str((a >> 4) & 3) + f"{a & 15:X}{b >> 4:X}{b & 15:X}"


def freeze_reading(pid, raw):
    """One freeze frame reading as (name, unit, text). Same conversions as live readings; PID 03 is shown as words."""
    if pid == 0x03:
        return "fuel system", "", FUEL_SYSTEM_STATUS.get(raw[0], f"status {raw[0]:02X}") if raw else "?"
    if pid in OBD_PIDS:
        name, unit, need, fn = OBD_PIDS[pid]
        if len(raw) >= need:
            return name, unit, f"{fn(raw):.1f}".rstrip("0").rstrip(".")
    return f"PID {pid:02X}", "", raw.hex(" ").upper()


def rec_desc(r):
    """Short description of a record, for the stall list."""
    if "obd_status" in r:
        return "OBD " + ("voltage" if r["pid"] == PID_ADAPTER_VOLTAGE else f"{r['pid']:02X}")
    if "status" in r:
        return "GPS"
    if "boot_reason" in r:
        return "boot"
    if "health" in r:
        return "health"
    if "perf" in r:
        return "perf"
    if "dtc" in r:
        return "codes"
    if "freeze" in r:
        return "freeze frame"
    return f"type {r['type']}"


def supported_pids(obd):
    """PIDs the car reported as supported (from the PID 00/20/40/60 answers), sorted; [] if none were logged."""
    found = set()
    for r in obd:
        if r["pid"] in SUPPORT_PIDS and r["obd_status"] == ELM_OK and len(r["raw"]) == 4:
            for i in range(32):
                if r["raw"][i // 8] & (0x80 >> (i % 8)):
                    found.add(r["pid"] + i + 1)
    return sorted(found)


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def haversine_m(lat1, lon1, lat2, lon2):
    r = 6371000.0
    p1, p2 = math.radians(lat1), math.radians(lat2)
    dp, dl = p2 - p1, math.radians(lon2 - lon1)
    a = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * r * math.asin(math.sqrt(a))


def parse(data: bytes):
    """Walk the file. Returns (records, stats). Bad data costs one byte, then we resync."""
    stats = dict(version=None, header_ok=False, records=0, crc_failures=0,
                 bytes_skipped=0, unknown_types=0, seq_gaps=0, seq_missing=0,
                 time_gaps=0, time_gap_ms=0, truncated_tail=0, zero_padding=0, bad_obd=0, bad_dtc=0, bad_freeze=0, gaps=[])
    if data[:4] != b"TLOG" or len(data) < 5:
        return [], stats
    stats["header_ok"] = True
    stats["version"] = data[4]

    recs = []
    i = 5
    last_good_end, crc_at, skip_at = 5, 0, 0      # where the last good record ended, and the counts at that point
    expect_seq = None
    last_t = None
    n = len(data)
    while i < n:
        if data[i] != MAGIC:
            stats["bytes_skipped"] += 1
            i += 1
            continue
        if n - i < HEADER_LEN:
            stats["truncated_tail"] = n - i
            break
        length = data[i + 2]
        if length > MAX_PAYLOAD:
            stats["bytes_skipped"] += 1
            i += 1
            continue
        total = HEADER_LEN + length + 2
        if n - i < total:
            stats["truncated_tail"] = n - i
            break
        body = data[i:i + HEADER_LEN + length]
        stored = struct.unpack_from("<H", data, i + HEADER_LEN + length)[0]
        if crc16(body) != stored:
            stats["crc_failures"] += 1
            stats["bytes_skipped"] += 1
            i += 1
            continue

        rtype = data[i + 1]
        seq, tms = struct.unpack_from("<II", data, i + 3)
        payload = data[i + HEADER_LEN:i + HEADER_LEN + length]

        if expect_seq is not None and seq != expect_seq:
            stats["seq_gaps"] += 1
            if seq > expect_seq:
                stats["seq_missing"] += seq - expect_seq
        expect_seq = seq + 1

        # The trouble-code and freeze-frame records are the same: written at open, stamped with when the car answered.
        # The boot record and the supported-PID answers are written when the file is opened, but stamped with the time
        # they happened (the answers can be minutes older than the trip). They are not part of the live timeline, so
        # they must not create a stall or move the start of the run.
        at_open = rtype in (REC_BOOT, REC_DTC, REC_FREEZE) or (rtype == REC_ELM and length == ELM_LEN and payload[0] in SUPPORT_PIDS)
        gap_ms = tms - last_t if (last_t is not None and not at_open) else 0
        if gap_ms > 1000:
            stats["time_gaps"] += 1
            stats["time_gap_ms"] += gap_ms
            stats["gaps"].append([last_t, gap_ms, len(recs) - 1])     # filled in below once the next record is built
        if not at_open:
            last_t = tms

        rec = dict(type=rtype, seq=seq, tms=tms)
        if rtype == REC_GPS and length == GPS_LEN:
            lat, lon, spd, alt, hdg, sats, status, utc = struct.unpack(GPS_FMT, payload)
            rec.update(lat=lat / 1e7, lon=lon / 1e7, mph=spd / 100.0, alt_m=alt / 10.0,
                       heading=hdg / 10.0, sats=sats, status=status, utc_ms=utc)
        elif rtype == REC_ELM and length == ELM_LEN:
            pid, status, nbytes, raw = struct.unpack(ELM_FMT, payload)
            if status > ELM_ERROR or nbytes > 4 or (status != ELM_OK and nbytes != 0):
                stats["bad_obd"] += 1          # CRC was fine but the contents make no sense
            else:
                raw = raw[:nbytes]
                rec.update(pid=pid, obd_status=status, raw=raw,
                           value=obd_value(pid, status, raw))
        elif rtype == REC_BOOT and length == 1:
            rec.update(boot_reason=payload[0])
        elif rtype == REC_HEALTH and length == HEALTH_LEN:
            rec.update(health=dict(zip(HEALTH_KEYS, struct.unpack(HEALTH_FMT, payload))))
        elif rtype == REC_PERF and length == PERF_LEN:
            rec.update(perf=dict(zip(PERF_KEYS, struct.unpack(PERF_FMT, payload))))
        elif rtype == REC_DTC and length >= DTC_HEAD_LEN:
            mode, light, count = payload[0], payload[1], payload[2]
            if mode in DTC_MODES and light in DTC_LIGHTS and count <= DTC_MAX_CODES and length == DTC_HEAD_LEN + 2 * count:
                codes = [struct.unpack_from(">H", payload, DTC_HEAD_LEN + 2 * k)[0] for k in range(count)]
                rec.update(dtc=dict(mode=mode, light=light, codes=codes))
            else:
                stats["bad_dtc"] += 1          # CRC was fine but the contents make no sense
        elif rtype == REC_FREEZE and length >= FREEZE_HEAD_LEN:
            code, count = struct.unpack_from(">HB", payload, 0)
            items, pos, ok = [], FREEZE_HEAD_LEN, count <= FREEZE_MAX_ITEMS
            for _ in range(count if ok else 0):
                if pos + 2 > length:
                    ok = False
                    break
                pid, nb = payload[pos], payload[pos + 1]
                pos += 2
                if nb < 1 or nb > 2 or pos + nb > length:
                    ok = False
                    break
                items.append((pid, bytes(payload[pos:pos + nb])))
                pos += nb
            if ok and pos == length:
                rec.update(freeze=dict(code=code, items=items))
            else:
                stats["bad_freeze"] += 1       # CRC was fine but the contents make no sense
        else:
            stats["unknown_types"] += 1
        if gap_ms > 1000:
            stats["gaps"][-1].append(len(recs))                         # index of the record after the gap
        recs.append(rec)
        stats["records"] += 1
        i += total
        last_good_end, crc_at, skip_at = i, stats["crc_failures"], stats["bytes_skipped"]

    # How the file ends. The car cuts the power with the file open, and a recovered file (chkdsk) is rounded up to
    # whole card blocks, so the end is normally: zero or one half-written record, then zeros. That is the power cut,
    # not damage, so it is reported on its own and not as a CRC failure or as skipped data.
    tail = data[last_good_end:]
    core = tail.rstrip(b"\0")
    if len(core) <= HEADER_LEN + MAX_PAYLOAD + 2 and (not core or core[0] == MAGIC):
        stats["crc_failures"], stats["bytes_skipped"] = crc_at, skip_at
        stats["truncated_tail"] = len(core)
        stats["zero_padding"] = len(tail) - len(core)
    return recs, stats


def fmt_utc(ms):
    s = ms // 1000
    return f"{s // 3600:02d}:{(s // 60) % 60:02d}:{s % 60:02d} UTC"


def summarize_obd(obd):
    live = [r for r in obd if r["pid"] not in SUPPORT_PIDS]      # the supported-PID answers are older than the trip
    span = (live[-1]["tms"] - live[0]["tms"]) / 1000.0 if live else 0.0
    ok = sum(1 for r in obd if r["obd_status"] == ELM_OK)
    nd = sum(1 for r in obd if r["obd_status"] == ELM_NO_DATA)
    er = sum(1 for r in obd if r["obd_status"] == ELM_ERROR)
    rate = f", {len(obd) / span:.1f} records/s" if span > 0 else ""
    print(f"  OBD records:         {len(obd)} (OK {ok}, NO_DATA {nd}, ERROR {er}){rate}")
    print("  OBD readings (OK only; NO DATA / ERROR are counted, never averaged in):")
    print(f"    {'signal':<16} {'n':>6} {'min':>9} {'mean':>9} {'max':>9}  unit   NO_DATA ERROR")
    pids = sorted({r["pid"] for r in obd} - set(SUPPORT_PIDS))
    for pid in pids:
        rs = [r for r in obd if r["pid"] == pid]
        vals = [r["value"] for r in rs if r["value"] is not None]
        n_nd = sum(1 for r in rs if r["obd_status"] == ELM_NO_DATA)
        n_er = sum(1 for r in rs if r["obd_status"] == ELM_ERROR)
        if vals:
            stat = f"{min(vals):>9.1f} {sum(vals) / len(vals):>9.1f} {max(vals):>9.1f}"
        else:
            stat = f"{'-':>9} {'-':>9} {'-':>9}"
        print(f"    {obd_name(pid):<16} {len(vals):>6} {stat}  {obd_unit(pid):<6} {n_nd:>7} {n_er:>5}")


def stall_cause(gap_ms, h):
    """Best guess at what froze the main loop, from the health record that covers the stall."""
    if h is None:
        return "no health record after it"
    gap_us = gap_ms * 1000
    parts = f"loop {h['loop_us'] / 1000:.0f} ms, SD flush {h['flush_us'] / 1000:.0f} ms, display {h['display_us'] / 1000:.0f} ms"
    if h["flush_us"] >= 0.8 * gap_us:
        why = "SD flush"
    elif h["display_us"] >= 0.8 * gap_us:
        why = "display"
    elif h["loop_us"] >= 0.8 * gap_us:
        why = "something else in the loop (not the flush or the display)"
    else:
        why = "not the main loop (the data stopped arriving)"
    return f"{why}  [{parts}]"


def summarize_health(health):
    n = len(health)
    print(f"  health records:      {n} (worst values per second, whole file)")
    for key, label, scale, unit in (("loop_us", "slowest loop pass", 1000, "ms"),
                                    ("flush_us", "slowest SD flush", 1000, "ms"),
                                    ("display_us", "slowest display update", 1000, "ms")):
        vals = [r["health"][key] for r in health]
        slow = sum(1 for v in vals if v > 500000)
        print(f"    {label:<24} max {max(vals) / scale:8.1f} {unit}   seconds over 500 ms: {slow}")
    last = health[-1]["health"]
    print(f"    dropped records: {last['dropped']}   OBD queue drops: {last['queue_drops']}   "
          f"free RAM: {min(r['health']['free_heap'] for r in health) / 1024:.0f} KB at the lowest")


def summarize_perf(perf):
    print(f"  loop breakdown:      {len(perf)} perf records (worst value in any one second)")
    for key, label in (("gps_us", "GPS read + parse"), ("logger_us", "logger update"), ("dash_us", "dashboard update")):
        print(f"    {label:<24} max {max(r['perf'][key] for r in perf) / 1000:8.1f} ms")
    rx = max(r["perf"]["gps_rx_peak"] for r in perf)
    print(f"    GPS buffer peak          {rx} of {GPS_RX_BUFFER} bytes ({100 * rx / GPS_RX_BUFFER:.0f}% full)")
    stacks = [r["perf"] for r in perf if r["perf"]["elm_stack_free"] or r["perf"]["loop_stack_free"]]
    if stacks:
        print(f"    least free stack         main loop {min(p['loop_stack_free'] for p in stacks)} B, "
              f"OBD task {min(p['elm_stack_free'] for p in stacks)} B")


def summarize_dtc(dtcs):
    print(f"  trouble code reports: {len(dtcs)}")
    for r in dtcs:
        d = r["dtc"]
        codes = ", ".join(dtc_text(c) for c in d["codes"]) or "none"
        print(f"    {r['tms'] / 1000.0:9.1f} s  {DTC_MODES[d['mode']]:<9} light {DTC_LIGHTS[d['light']]:<7} codes: {codes}")


def summarize_freeze(frames):
    print(f"  freeze frames: {len(frames)}")
    for r in frames:
        f = r["freeze"]
        which = dtc_text(f["code"]) if f["code"] else "code not reported"
        print(f"    {r['tms'] / 1000.0:9.1f} s  snapshot for {which}")
        for pid, raw in f["items"]:
            name, unit, text = freeze_reading(pid, raw)
            print(f"      {name:<16} {text} {unit}".rstrip())


def summarize(path, recs, st, show_gaps=False):
    gps = [r for r in recs if "status" in r]
    obd = [r for r in recs if "obd_status" in r]
    boots = [r for r in recs if "boot_reason" in r]
    health = [r for r in recs if "health" in r]
    perf = [r for r in recs if "perf" in r]
    dtcs = [r for r in recs if "dtc" in r]
    freezes = [r for r in recs if "freeze" in r]
    print(path)
    if not st["header_ok"]:
        print("  NOT A TLOG FILE (bad header)")
        return
    print(f"  format version:      {st['version']}")
    print(f"  records read:        {st['records']}")
    print(f"  CRC failures:        {st['crc_failures']}")
    print(f"  bytes skipped:       {st['bytes_skipped']}")
    print(f"  sequence gaps:       {st['seq_gaps']}  ({st['seq_missing']} records missing)")
    print(f"  logging stalls >1s:  {st['time_gaps']}  ({st['time_gap_ms'] / 1000:.1f} s total)")
    for b in boots:
        why = BOOT_REASONS.get(b["boot_reason"], f"unknown ({b['boot_reason']})")
        print(f"  board restarted because: {why} (running {b['tms'] / 1000.0:.1f} s when this file was opened)")
    if show_gaps and st["gaps"]:
        print("  stalls (time into run, length, record before -> record after):")
        for t0, ms, before, *after in st["gaps"]:
            nxt = rec_desc(recs[after[0]]) if after else "?"
            line = f"    {t0 / 1000.0:9.1f} s  {ms / 1000.0:6.2f} s  {rec_desc(recs[before])} -> {nxt}"
            if health:                                   # the first health record written after the stall covers it
                h = next((r["health"] for r in health if r["tms"] >= t0 + ms), None)
                line += "   cause: " + stall_cause(ms, h)
            print(line)
    if st["truncated_tail"]:
        print(f"  truncated last record: {st['truncated_tail']} bytes (power cut mid-write)")
    if st["zero_padding"]:
        print(f"  unused space at end:   {st['zero_padding']} bytes (card block rounding, not data)")
    if st["unknown_types"]:
        print(f"  unknown record types: {st['unknown_types']}")
    if st["bad_obd"]:
        print(f"  OBD records with impossible contents: {st['bad_obd']}")
    if st["bad_dtc"]:
        print(f"  trouble code records with impossible contents: {st['bad_dtc']}")
    if st["bad_freeze"]:
        print(f"  freeze frame records with impossible contents: {st['bad_freeze']}")
    if health:
        summarize_health(health)
    if perf:
        summarize_perf(perf)
    if dtcs:
        summarize_dtc(dtcs)
    if freezes:
        summarize_freeze(freezes)
    if obd:
        summarize_obd(obd)
        sup = supported_pids(obd)
        if sup:
            print("  PIDs this car supports: " + " ".join(f"{p:02X}" for p in sup))
            print(f"    fuel tank level (2F): {'yes' if 0x2F in sup else 'no'}   MAF airflow (10): {'yes' if 0x10 in sup else 'no'}")
    if not gps:
        return

    names = {0: "LINK_LOST", 1: "NO_FIX", 2: "OK"}
    counts = {k: sum(1 for r in gps if r["status"] == k) for k in names}
    print("  GPS records by status: " + ", ".join(f"{names[k]} {v}" for k, v in counts.items()))

    dur = (gps[-1]["tms"] - gps[0]["tms"]) / 1000.0
    print(f"  duration:            {dur:.1f} s ({st['records'] / dur:.2f} records/s)" if dur > 0
          else "  duration:            0 s")

    utcs = [r["utc_ms"] for r in gps if r["utc_ms"]]
    if utcs:
        print(f"  GPS time span:       {fmt_utc(utcs[0])} -> {fmt_utc(utcs[-1])}")
    else:
        print("  GPS time span:       none (module never reported a time)")

    good = [r for r in gps if r["status"] == 2]
    if good:
        raw = 0.0      # sum of position jumps: inflated by drift when stationary
        moving = 0.0   # speed x time, only while moving above MIN_MOVING_MPH
        for a, b in zip(good, good[1:]):
            dt = b["tms"] - a["tms"]
            if dt <= 2000:
                raw += haversine_m(a["lat"], a["lon"], b["lat"], b["lon"])
                if b["mph"] >= MIN_MOVING_MPH:
                    moving += b["mph"] * 0.44704 * dt / 1000.0
        print(f"  distance (speed-based, >= {MIN_MOVING_MPH:.0f} mph): {moving / 1609.344:.2f} mi")
        print(f"  raw path length:     {raw / 1609.344:.2f} mi (includes GPS drift when stationary)")
        print(f"  top speed:           {max(r['mph'] for r in good):.1f} mph")
        print(f"  max satellites:      {max(r['sats'] for r in good)}")
    else:
        print("  no OK fixes in this file, so no distance or speed to report")


def main():
    global GPS_RX_BUFFER
    ap = argparse.ArgumentParser(description="Summarize a TLOG trip file")
    ap.add_argument("file")
    ap.add_argument("--csv", help="write GPS records to this CSV file")
    ap.add_argument("--obd-csv", help="write OBD records to this CSV file (one row per reading)")
    ap.add_argument("--gps-buffer", type=int, default=GPS_RX_BUFFER, metavar="BYTES",
                    help="size of the GPS receive buffer the firmware had when the file was recorded (1024 before the Dec 29 change, 4096 after)")
    ap.add_argument("--gaps", action="store_true", help="list every logging stall over 1 s and what was logged either side")
    ap.add_argument("--plot", action="store_true", help="plot the route and speed (needs matplotlib)")
    args = ap.parse_args()
    GPS_RX_BUFFER = args.gps_buffer

    with open(args.file, "rb") as f:
        data = f.read()
    recs, st = parse(data)
    summarize(args.file, recs, st, args.gaps)

    gps = [r for r in recs if "status" in r]
    if args.csv:
        with open(args.csv, "w") as f:
            f.write("seq,t_ms,status,lat,lon,mph,alt_m,heading,sats,utc_ms\n")
            for r in gps:
                f.write(f"{r['seq']},{r['tms']},{r['status']},{r['lat']:.7f},{r['lon']:.7f},"
                        f"{r['mph']:.2f},{r['alt_m']:.1f},{r['heading']:.1f},{r['sats']},{r['utc_ms']}\n")
        print(f"  wrote {len(gps)} rows to {args.csv}")
    if args.obd_csv:
        obd = [r for r in recs if "obd_status" in r]
        with open(args.obd_csv, "w") as f:
            f.write("seq,t_ms,pid,signal,status,value,unit,raw_hex\n")
            for r in obd:
                v = "" if r["value"] is None else f"{r['value']:.3f}"
                f.write(f"{r['seq']},{r['tms']},{r['pid']:02X},{obd_name(r['pid'])},"
                        f"{ELM_STATUS_NAMES[r['obd_status']]},{v},{obd_unit(r['pid'])},{r['raw'].hex()}\n")
        print(f"  wrote {len(obd)} rows to {args.obd_csv}")
    if args.plot:
        try:
            import matplotlib.pyplot as plt
        except ImportError:
            sys.exit("matplotlib not installed: pip install matplotlib")
        good = [r for r in gps if r["status"] == 2]
        if not good:
            sys.exit("nothing to plot: no OK fixes")
        fig, (a1, a2) = plt.subplots(1, 2, figsize=(11, 4))
        sc = a1.scatter([r["lon"] for r in good], [r["lat"] for r in good],
                        c=[r["mph"] for r in good], s=6)
        fig.colorbar(sc, ax=a1, label="mph")
        a1.set_xlabel("longitude"); a1.set_ylabel("latitude"); a1.set_title("route")
        a2.plot([r["tms"] / 1000 for r in good], [r["mph"] for r in good])
        a2.set_xlabel("seconds since boot"); a2.set_ylabel("mph"); a2.set_title("speed")
        plt.tight_layout()
        plt.show()


if __name__ == "__main__":
    main()
