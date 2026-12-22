"""Checks for how read_trip.py reads the end of a file. Run: python3 -m unittest test_read_trip (from this folder).

The car cuts the power with the file open, and a file recovered by chkdsk is rounded up to whole card blocks,
so a normal ending is: a half-written record, then zeros. That must not be reported as damage. Real damage
(a bad record in the middle, or junk at the end) must still be."""
import struct
import unittest

import read_trip as rt


def record(seq, rtype=rt.REC_BOOT, payload=b"\x01", tms=0):
    body = bytes([rt.MAGIC, rtype, len(payload)]) + struct.pack("<II", seq, tms) + payload
    return body + struct.pack("<H", rt.crc16(body))


def trip(*parts):
    return b"TLOG\x01" + b"".join(parts)


class FileEnding(unittest.TestCase):
    def test_clean_file_has_no_failures_and_no_padding(self):
        _, st = rt.parse(trip(record(0), record(1), record(2)))
        self.assertEqual((st["records"], st["crc_failures"], st["bytes_skipped"]), (3, 0, 0))
        self.assertEqual((st["truncated_tail"], st["zero_padding"]), (0, 0))

    def test_half_written_last_record_then_zeros_is_a_power_cut_not_damage(self):
        half = record(3, tms=0x11223344)[:11]            # the header only; its last byte is not a zero
        _, st = rt.parse(trip(record(0), record(1), record(2), half, b"\0" * 5000))
        self.assertEqual(st["records"], 3)
        self.assertEqual((st["crc_failures"], st["bytes_skipped"]), (0, 0))
        self.assertEqual((st["truncated_tail"], st["zero_padding"]), (11, 5000))

    def test_complete_record_with_a_bad_crc_at_the_very_end_is_a_power_cut(self):
        bad = bytearray(record(3)); bad[-1] ^= 0xFF
        _, st = rt.parse(trip(record(0), record(1), record(2), bytes(bad), b"\0" * 100))
        self.assertEqual((st["records"], st["crc_failures"]), (3, 0))
        self.assertEqual(st["truncated_tail"], len(bad))

    def test_only_zeros_after_the_last_record_is_just_padding(self):
        _, st = rt.parse(trip(record(0), record(1), b"\0" * 300))
        self.assertEqual((st["crc_failures"], st["bytes_skipped"], st["truncated_tail"], st["zero_padding"]), (0, 0, 0, 300))

    def test_a_bad_record_in_the_middle_is_still_a_crc_failure(self):
        bad = bytearray(record(1)); bad[-1] ^= 0xFF
        _, st = rt.parse(trip(record(0), bytes(bad), record(2), record(3)))
        self.assertEqual(st["records"], 3)
        self.assertGreaterEqual(st["crc_failures"], 1)
        self.assertGreater(st["bytes_skipped"], 0)

    def test_lots_of_junk_at_the_end_is_not_called_a_power_cut(self):
        junk = bytes([rt.MAGIC]) + bytes(range(1, 200))
        _, st = rt.parse(trip(record(0), record(1), junk))
        self.assertEqual(st["truncated_tail"], 0)
        self.assertGreater(st["bytes_skipped"], 0)


if __name__ == "__main__":
    unittest.main()
