<p align="center">
  <img src="branding/logo.svg" alt="OpenRowCoach" height="72">
</p>

# OpenRowCoach

An open-source rowing computer in the spirit of a SpeedCoach — running on the **M5Stack Tab5**, with optional **OpenRowCoach Oar Sensors** (M5Stack StickS3) on every oar.

Stroke rate comes from the built-in motion sensor, split and distance from GPS, and heart rate from any Bluetooth chest strap or Garmin watch. Sessions are logged to the microSD card for on-device review and export.

## Why OpenRowCoach

Good rowing data should not be reserved for those who can spend $500 or more on a device. OpenRowCoach is a serious attempt to make this technology accessible to rowers on a budget and to youth rowers who simply can't afford that.

The Oar Sensors are what set it apart: they show the timing and movement of every oar, for about **$25 per oar**. As far as we know, nobody has successfully done this at that price before. Mounting takes a 3D-printed tub (see [Case](#case)) and one inexpensive 50–60 mm o-ring per oar — about $5 for a pack of 10.

<p align="center">
  <img src="shots/device-boat.jpg" alt="OpenRowCoach mounted in a rowing boat" width="49%">
  <img src="shots/device-oars.jpg" alt="OpenRowCoach Oar Sensors mounted on the oars" width="49%">
</p>

## Try the live demo

**[Launch the browser demo](https://fusiscaesar.github.io/Open-Row-Coach/demo/)** — the real OpenRowCoach screens running directly in your browser. No hardware or account needed.

Tap through Home, Map, Training, and Crew while a real quad recording plays. Pause, change playback speed, or switch English/Dutch and day/night from the strip below the screen.

![Home screen](shots/main.png)

## Go deeper with the Analysis site

OpenRowCoach works fully stand-alone. If you want more, **[openrowcoach.com](https://openrowcoach.com/)** is an optional companion for rowers and coaches looking for an extra edge, and for anyone who just loves rowing data.

- See your session on a map, with splits, rate, and heart rate.
- Study every stroke and compare sessions at the same stroke rate.
- Replay the oars and see the timing of each seat, if you row with Oar Sensors.
- Share sessions with your crew, team, or club.

You can explore a demo session there without an account. Sign in with your email to add your own.

## Hardware

| Part | Notes |
| --- | --- |
| M5Stack Tab5 (C145 / K145) | 1280×720 display, BMI270 motion sensor, camera, microSD, battery, Bluetooth, 2.4 GHz Wi-Fi |
| GPS unit (Unit GNSS v1.1) | Plug into **Port A** (red Grove); other compatible UART GPS units also work |
| microSD card | FAT32 |
| Heart-rate sensor (optional) | Any Bluetooth strap, or a Garmin watch with HR broadcast enabled |
| M5Stack StickS3 (optional, experimental) | One per oar for OpenRowCoach Oar Sensors, up to eight total |
| Case / mount | 3D-printable, see [Case](#case). OpenRowCoach is not water resistant |

### Case

The OpenRowCoach Case is still being refined to become a waterproof case, so don't rely on it to keep water out yet. Updated designs will be added to this repository.

| Design | Editable (Layerling) | 3D print |
| --- | --- | --- |
| OpenRowCoach Case and Lid | [.lyl](case/OpenRowCoach%20Case%20and%20Lid.lyl) | [.3mf](case/OpenRowCoach%20Case%20and%20Lid.3mf) |
| OpenRowCoach Oar Sensor Tub and Lids | [.lyl](case/OpenRowCoach%20Oar%20Sensor%20Tub%20and%20Lids.lyl) | [.3mf](case/OpenRowCoach%20Oar%20Sensor%20Tub%20and%20Lids.3mf) |

The designs are made in Layerling. Open the `.lyl` files there to change them to your liking.

Mounting an Oar Sensor Tub takes one inexpensive 50–60 mm o-ring — about $5 for a pack of 10. Printing the tubs and lids is straightforward, and anyone with a 3D printer is usually happy to print a few for you.

## Building and flashing

### Flash from your browser

The easiest way — Chrome or Edge on a computer, plus a USB-C data cable:

1. Open the [install page](https://fusiscaesar.github.io/Open-Row-Coach/).
2. Plug in your OpenRowCoach device (or an OpenRowCoach Oar Sensor) and choose its button.
3. Select the USB port when the browser asks.

Erase the device on a first install; leave data in place when updating to keep Wi-Fi, paired sensors, and settings. If no port appears, hold the boot button while resetting. If the screen stays black, flash the other hardware revision button.

### Build it yourself

PlatformIO (pioarduino `55.03.313`, board `m5stack-tab5-p4`):

```powershell
$env:PYTHONIOENCODING='utf-8'
python -m platformio run -e tab5 -t upload --upload-port COM10
```

- `tab5` — original hardware (chip revision below 300)
- `tab5x` — newer hardware (chip revision 300+)
- `tab5_sim` — simulated rowing and GPS for desk testing

OpenRowCoach Oar Sensor firmware lives in [`stick/`](stick/):

```powershell
cd stick
python -m platformio run -e sticks3 -t upload
```

Releases are built by CI on each `v*` tag (`.github/workflows/release.yml`); write user-facing release notes in [`web/notes.json`](web/notes.json) in English and Dutch. Configure the [oar signing key](docs/oar-signing.md) before shipping wireless sensor updates.

## Using it

Tap **START** to record, **LAP** to split, and **STOP** then **CONFIRM** to finish. Stroke rate and split already appear live before you press START; distance, track, and logging run during a session.

- **Home** — eight rearrangeable tiles (split, rate, distance, time, metres per stroke, heart rate, and more), with optional camera or map picture-in-picture.
- **Map** — offline waterway maps, live track, targets, and segments you can race against.
- **Crew (Live Oars)** — live oar angles and catch/finish timing per seat with OpenRowCoach Oar Sensors. During recording, the arrow beside split compares GPS speed over the last five strokes with the previous five. A green up arrow means at least 3% faster, an amber down arrow means at least 3% slower, and a dash means a smaller change. The indicator disappears when GPS data is missing, heading changes by more than 15°, or rate changes by more than 0.5 spm. Wind and current can also change your speed.
- **Experimental** — in Advanced mode, pull down the menu and tap **Experimental** to open **Catch & Connection**. It stays outside the normal page cycle. **Back** returns to the previous rowing page.
- **Training** — hands-free interval programs: build once, tap **ARM**, and row. OpenRowCoach counts you in, switches efforts, and stops the recording automatically.
- **Sessions** — review, rename, upload, and clean up recordings on the card.
- **Settings** — stroke detection, display, sensors, Wi-Fi, account, and system.

On **Catch & Connection**, row at a steady rate with sensors that report blade rotation. The screen compares the last five strokes with 12–40 earlier strokes at a similar rate. The circle shows when the hull starts gaining speed after oar reversal. The diamond shows when the blades reach half-square before reversal. Right means later for both. **Details** shows milliseconds. **Square earlier** appears only when both events are at least 10 ms later than usual on four of five strokes each. Treat this as a prompt to experiment. The screen cannot measure blade force or tell whether the change improved efficiency.

A Shelly BLU button works as a handlebar remote (single click = next screen, long press = start/stop, triple long press = Crew when available).

<p align="center">
  <img src="shots/map_screen.png" alt="Map screen" width="49%">
  <img src="shots/training.png" alt="Training screen" width="49%">
</p>

### Oar sensors (experimental)

Fit one OpenRowCoach Oar Sensor per measured oar (port, starboard, or both when sculling). Each sensor measures oar angle, catch and finish, feathering, and shaft tilt, broadcasting over Bluetooth with no connection to maintain.

On a StickS3 with the display awake, press **B** to cycle through angle, large ID and battery diagnostics. **Double-tap A** opens the menu as usual. The [battery check](docs/oar-bench.md#sticks3-battery-check) explains the readings.

<a id="manage-sticks-from-the-tab5"></a>
On the **Crew** screen you see every oar move, how early or late each seat catches and finishes against the stroke seat, and crew spread. Pairing, mounting, zeroing, and wireless sensor updates are handled in **Settings → Sensors → Oar sensors**. Try it without hardware via [`tab5_sim`](#build-it-yourself) or [`tools/oar_sim.py`](tools/oar_sim.py).

![Crew screen with OpenRowCoach Oar Sensors](shots/oars.png)

## Session logs & Strava

Each session writes CSV files to `/rowing/` on the microSD card — strokes, per-second GPS/heart-rate, laps, oar data, training results, detector settings, and optional 100 Hz raw motion — all on one shared clock.

OpenRowCoach can also send sessions to Strava over Wi-Fi (manually from **Sessions**, or automatically for new recordings via **Settings → Account → Strava**). Raw motion data is never sent to Strava.

## Offline maps

Vector maps (`.rmap`, OpenStreetMap data) load automatically for your GPS area — no network needed on the water. Between sessions, tap **MAPS** on the Map screen to download a library water or draw a custom area over Wi-Fi.

On a PC, you can also build maps with [`tools/make_map.py`](tools/make_map.py) and upload them with `tools/send_file.py`.

## Serial tools

USB serial scripts in [`tools/`](tools/) hold DTR/RTS low so OpenRowCoach does not reset:

```powershell
python tools\fetch.py COM10 latest        # download the newest session
python tools\serial_log.py COM10 60       # status line every 5 s and every stroke
python tools\screenshot.py COM10 shots\main.png
python tools\send.py COM10 N              # next screen
```

## Contributing

Rowers and developers are both welcome. Firmware lives in `src/` and `stick/`, the web installer in `web/`, and the browser demo in [`demo/`](demo/) (see [`demo/README.md`](demo/README.md)).

Run `python tests/test_repository_boundary.py` before committing.

## License

MIT License — Copyright (c) 2026 Marco de Keizer
