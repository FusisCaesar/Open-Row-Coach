"""Validate installer choices locally and split firmware after release staging."""
import json
from pathlib import Path
import unittest


WEB = Path(__file__).resolve().parents[1] / "web"


class InstallerTest(unittest.TestCase):
    def test_installer_variants(self):
        page = (WEB / "index.html").read_text(encoding="utf-8")
        notes = json.loads((WEB / "notes.json").read_text(encoding="utf-8"))
        self.assertEqual(len(notes["en"]), len(notes["nl"]))
        self.assertTrue(notes["en"])
        self.assertIn("notes.json", page)
        staged = (WEB / "ota.json").exists()
        if staged:
            version = json.loads((WEB / "ota.json").read_text())["version"]
        for variant in ("tab5", "tab5x", "sticks3", "sticks3_cal"):
            with self.subTest(variant=variant):
                name = f"manifest-{variant}.json"
                self.assertEqual(page.count(f'manifest="{name}"'), 1)
                manifest = json.loads((WEB / name).read_text(encoding="utf-8"))
                # ESP Web Tools erases non-Improv devices if it skips the prompt.
                self.assertIs(manifest["new_install_prompt_erase"], True)
                build, = manifest["builds"]
                stick = variant.startswith("sticks3")
                self.assertEqual(build["chipFamily"], "ESP32-S3" if stick else "ESP32-P4")
                prefix = f"firmware/{variant}"
                self.assertEqual(build["parts"], [
                    {"path": f"{prefix}.bootloader.bin", "offset": 0 if stick else 0x2000},
                    {"path": f"{prefix}.partitions.bin", "offset": 0x8000},
                    {"path": "firmware/boot_app0.bin", "offset": 0xe000},
                    {"path": f"{prefix}.firmware.bin", "offset": 0x10000},
                ])
                if not staged:
                    continue
                self.assertEqual(manifest["version"], version)
                ota = json.loads((WEB / "ota.json").read_text(encoding="utf-8"))
                self.assertEqual(ota["notes"]["en"], notes["en"])
                self.assertEqual(ota["notes"]["nl"], notes["nl"])
                factory = (WEB / f"{prefix}.factory.bin").read_bytes()
                for part in build["parts"]:
                    data = (WEB / part["path"]).read_bytes()
                    start = part["offset"]
                    self.assertTrue(data, part["path"])
                    if start < 0xe000:
                        self.assertLessEqual(start + len(data), 0x9000, "would overwrite NVS")
                    self.assertTrue(factory.startswith(data, start), part["path"])


if __name__ == "__main__":
    unittest.main()
