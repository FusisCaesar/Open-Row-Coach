"""Run with python tests/test_stick_cal.py. No stick or serial driver needed."""
import csv
import io
import os
import struct
import sys
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import stick_cal


def block(index, count=40, start=7000000):
    raw = bytearray(1024)
    struct.pack_into("<4sIHHIQ36s", raw, 0, b"CAL1", index, 0x4BE3, count, 7, start, b"test build")
    for i in range(count):
        struct.pack_into("<I9hH", raw, 60 + 24 * i, (40 * index + i + 1) * 10000,
                         2048, -1024, 0, -800, 16, 32, -432, -32768, 72, 123)
    struct.pack_into("<I", raw, 1020, zlib.crc32(raw[:1020]))
    return raw


class Port:
    def __init__(self, replies):
        self.replies = iter(replies)
        self.commands = []

    def write(self, cmd):
        self.commands.append(cmd)
        self.buffer = io.BytesIO(next(self.replies))

    def readline(self):
        return self.buffer.readline()

    def read(self, n):
        return self.buffer.read(n)

    def reset_input_buffer(self):
        self.buffer = None


class CalibrationTest(unittest.TestCase):
    def test_download_retries_and_exports_only_written_samples(self):
        bad = block(0)
        bad[203] ^= 1
        port = Port([b"[oar] battery\n[cal] 4BE3 SAVED 2\n",
                     b"[cal] DATA 0\n" + bad, b"[cal] DATA 0\n" + block(0),
                     b"[cal] DATA 1\n" + block(1, 2)])
        stick, state, count = stick_cal.status(port)
        self.assertEqual((stick, state, count), ("4BE3", "SAVED", 2))
        data = stick_cal.download(port, stick, count)
        self.assertEqual(port.commands, [b"K?\n", b"K0\n", b"K0\n", b"K1\n"])
        stream = io.StringIO()
        stick_cal.write_csv(stream, stick, *data)
        rows = list(csv.DictReader(io.StringIO(stream.getvalue())))
        self.assertEqual(len(rows), 42)
        self.assertEqual(rows[-1], {
            "stick": "4BE3", "elapsed_s": "0.420000", "stick_us": "7420000",
            "ax_g": "1.0", "ay_g": "-0.5", "az_g": "0.0",
            "gx_dps": "-50.0", "gy_dps": "1.0", "gz_dps": "2.0",
            "angle_deg": "-43.2", "feather_deg": "", "tilt_deg": "7.2",
            "stroke_count": "123", "imu_type": "7", "build": "test build",
        })

    def test_reject_incomplete_mixed_and_active_logs(self):
        with self.assertRaisesRegex(RuntimeError, "CRC"):
            stick_cal.download(Port([b"[cal] DATA 0\nshort"] * 5), "4BE3", 1)
        with self.assertRaisesRegex(RuntimeError, "Inconsistent"):
            stick_cal.download(Port([b"[cal] DATA 0\n" + block(0), b"[cal] DATA 1\n" + block(1, start=8)]),
                               "4BE3", 2)
        with self.assertRaisesRegex(RuntimeError, "REC"):
            stick_cal.status(Port([b"[cal] ERR REC\n"]))

    def test_erase_requires_the_connected_stick_id(self):
        port = Port([b"[cal] READY\n"])
        with self.assertRaisesRegex(RuntimeError, "ID"):
            stick_cal.erase(port, "4BE3", "1234")
        self.assertEqual(port.commands, [])
        stick_cal.erase(port, "4BE3", "4be3")
        self.assertEqual(port.commands, [b"K!4BE3\n"])


if __name__ == "__main__":
    unittest.main()
