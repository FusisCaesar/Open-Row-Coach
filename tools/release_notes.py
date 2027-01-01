"""Validate web/notes.json and render the GitHub release body."""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NOTES = ROOT / "web" / "notes.json"
MAX_NOTES = 6
MAX_LEN = 90


def load_notes():
    data = json.loads(NOTES.read_text(encoding="utf-8"))
    en, nl = data.get("en"), data.get("nl")
    if not isinstance(en, list) or not isinstance(nl, list) or not en or len(en) != len(nl):
        raise SystemExit("web/notes.json needs matching non-empty en and nl lists")
    if len(en) > MAX_NOTES:
        raise SystemExit(f"web/notes.json allows at most {MAX_NOTES} notes")
    for lang, lines in (("en", en), ("nl", nl)):
        for line in lines:
            if not isinstance(line, str) or not line.strip() or len(line) > MAX_LEN or not line.isascii():
                raise SystemExit(f"web/notes.json {lang} note must be ASCII and at most {MAX_LEN} characters: {line!r}")
    return data


def github_body(version, sha, repository):
    data = load_notes()
    bullets = "\n".join(f"- {line}" for line in data["en"])
    tag = version if version.startswith("v") else f"v{version}"
    return f"""## New in {tag}

{bullets}

The tablet shows these changes before you install the update. Update from Settings → System, or use the [USB installer](https://fusiscaesar.github.io/Open-Row-Coach/) and leave **Erase device** unchecked to keep your settings. StickS3 oar sensors have an update too: install it from the tablet under Oar sensors, button **UPDATE**.

**Calibration via USB:** Choose **Oar sensor (StickS3 Calibration)** in the [web installer](https://fusiscaesar.github.io/Open-Row-Coach/#calibration). Back up any recordings first. Leave **Erase device** unchecked to retain the stick's link and settings. If you see **CAL PREP**, follow the storage instructions on the installer page.

**Oar sensors (experimental):** Sticks older than v1.19.0 still broadcast rowing data but need a one-time USB update from the [installer](https://fusiscaesar.github.io/Open-Row-Coach/) to enable management. In Settings → Oar sensors, select the seat and side, then Management to link the stick, change its broadcast rate or confirm power-off.

Standard sticks can receive newer signed releases from the tablet's SD card. Calibration sticks support remote recording controls but remain USB-only for updates. See the [management guide](https://github.com/{repository}/blob/{sha}/README.md#manage-sticks-from-the-tab5) and [hardware checks](https://github.com/{repository}/blob/{sha}/docs/oar-bench.md) before use.

Factory images:

- `tab5.factory.bin` is the original OpenRowCoach hardware (chip revision below 300), the tested build.
- `tab5x.factory.bin` is the newer OpenRowCoach (chip revision 300 and above). It has not been run on hardware.
- `sticks3.factory.bin` is the experimental oar sensor for the M5Stack StickS3.
- `sticks3_cal.factory.bin` is the optional StickS3 calibration recorder. Flash over USB at `0x0` only. It replaces the second OTA slot and SPIFFS with recording space. Back up recordings before switching builds. Factory flashing clears pairing and settings.

Built from `{sha}`. The installer site at
https://fusiscaesar.github.io/Open-Row-Coach/ is deployed from the same build.
"""


def main():
    load_notes()
    if len(sys.argv) == 1:
        print("notes ok")
        return
    if sys.argv[1] == "--github-body" and len(sys.argv) == 5:
        sys.stdout.write(github_body(sys.argv[2], sys.argv[3], sys.argv[4]))
        return
    raise SystemExit("usage: release_notes.py [--github-body VERSION SHA REPOSITORY]")


if __name__ == "__main__":
    main()
