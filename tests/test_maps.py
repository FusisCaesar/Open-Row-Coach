"""Check the committed Tromp map without the embedded toolchain."""
from pathlib import Path
import json
import math
import re
import struct
import unittest

ROOT = Path(__file__).resolve().parents[1]
S0047_START = (52.2204412, 5.1282548)


def header(path):
    raw = path.read_bytes()[:84]
    assert raw[:4] == b"RMAP"
    olat, olon = struct.unpack_from("<dd", raw, 8)
    minx, miny, maxx, maxy = struct.unpack_from("<iiii", raw, 24)
    name = raw[40:72].split(b"\0")[0].decode()
    mlon = 111320.0 * math.cos(math.radians(olat))
    return name, (olat + miny / 10 / 111320.0, olon + minx / 10 / mlon, olat + maxy / 10 / 111320.0, olon + maxx / 10 / mlon)


class TrompMapTest(unittest.TestCase):
    def test_covers_course_targets_and_s0047(self):
        name, (south, west, north, east) = header(ROOT / "maps" / "tromp.rmap")
        self.assertEqual(name, "Tromp")
        pins = re.findall(r"\{(5\d\.\d+),\s*(\d\.\d+)\}", (ROOT / "src" / "tromp.h").read_text())
        self.assertEqual(len(pins), 5)
        for lat, lon in [(float(a), float(b)) for a, b in pins] + [S0047_START]:
            with self.subTest(lat=lat, lon=lon):
                self.assertTrue(south <= lat <= north and west <= lon <= east)

    def test_attribution_metadata(self):
        meta = json.loads((ROOT / "maps" / "tromp.rmap.json").read_text(encoding="utf-8"))
        self.assertIn("OpenStreetMap contributors", meta["attribution"])
        self.assertEqual(meta["license"], "ODbL 1.0")
        self.assertEqual(meta["bytes"], (ROOT / "maps" / "tromp.rmap").stat().st_size)


if __name__ == "__main__":
    unittest.main()
