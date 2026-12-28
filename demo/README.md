# Browser demo of the tablet

The Tab5's own screens, compiled to WebAssembly and drawn on a canvas. `src/ui.cpp` and the modules it
uses run unchanged: the same drawing code, touch handling and layout as on the device. Only the hardware
underneath is replaced.

This is the player. It is not the analysis site: the Analysis repository will embed it and feed it a
recording.

## Build and run

You need the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html) (`em++` on the
PATH; built with 7.0.5) and Node 18+ for the smoke test.

```sh
cd demo
make deps     # once: fetches M5GFX, M5Unified and TinyGPSPlus into build/deps, at the commits pinned in the Makefile
make          # build/dist/{index.html,demo.js,openrowcoach_demo.js,openrowcoach_demo.wasm}
make test     # runs the build in Node: Home draws, taps, language and theme, the recording matches its card files, and the message protocol
make serve    # http://localhost:8000/
```

`make` uses the libraries PlatformIO already downloaded under `.pio/libdeps/*/` when they exist. To use
other copies set `M5GFX_SRC`, `M5UNIFIED_SRC` and `TINYGPS_SRC` to their `src` folders. The firmware
version shown on screen comes from `FW_VERSION` (default: the exact git tag, else `0.0.0-dev`). Any static
file server will do: the build is single-threaded, so no COOP/COEP headers are needed.

## How it works

```
demo/
  main.cpp          WebAssembly entry: demo_init, demo_pointer, demo_step, demo_frame
  data/             the bundled recording, S0063 (the files the tablet writes to its card), embedded in the wasm
  shim/             host versions of the platform headers (Arduino, M5Unified, FreeRTOS, Preferences, ...)
    m5_shim.cpp       virtual clock, touch, the single-threaded task stand-in
  stubs/            stand-ins for firmware modules that need hardware, a network or an SD card
  mapfs/            a read-only SD_MMC for src/map_data.cpp, so it reads the bundled /map/tromp.rmap
  web/              the page: index.html (controls), demo.js (runs the tablet), embed.js (postMessage protocol)
  smoke.mjs         Node check used by `make test`: Home draws, takes a tap, language, theme, restart
  embed_test.mjs    Node check used by `make test`: the postMessage protocol
  replay_check.mjs  Node check used by `make test`: the replay against the S0063 card files
  cut_recording.py  cuts a seamless loop for data/ out of a recording
  Makefile
```

- **One thread, virtual clock.** `demo_step(ms)` moves the tablet's clock and runs the firmware's main loop
  (`rtclock`, `metrics`, `training::session`, `oars`, `sysinfo`, `ui::loop`) every 10 ms of it, exactly as
  `main.cpp` does. `millis()` and `esp_timer_get_time()` read that clock, so pause and 2x/4x speed are just
  a different step size. A `ulTaskNotifyTake` wait unwinds the task body and the next
  `xTaskNotifyGive` runs it again, which is all `ui.cpp`'s map task needs.
- **Display.** `M5.Display` is one 1280x720 RGB565 canvas drawn by the real M5GFX software renderer.
  `demo_frame()` returns it as RGBA. Rotation and brightness requests do nothing; `fb::push` is a sprite copy.
- **Touch.** The page queues pointer events with `demo_pointer(down, x, y)`. They go through M5Unified's
  own `Touch_Class` state machine, so taps, holds and drags are recognised as on the device.
- **Settings.** An in-memory `Preferences`. The demo starts as an Advanced tablet, shows the splash, and then
  goes on as "Row offline" would; the sign-in and Wi-Fi pages need a network.

## Stand-ins

| Needed by | Stand-in |
| --- | --- |
| Touch (`M5.Touch`) | M5Unified's `Touch_Class`, fed from the page |
| Clock (`millis`, `esp_timer`) | virtual clock in `shim/m5_shim.cpp` |
| FreeRTOS tasks, queues, mutexes, critical sections | `shim/freertos/`, single-threaded |
| NVS (`Preferences`) | in memory, factory defaults on every load |
| Display, PPA (`display_fb`) | canvas copy in `stubs/display_fb.cpp` |
| IMU (`imu`) and GPS (`gps`) | the firmware's own `src/imu_stroke.cpp` and `src/gps_nav.cpp`, fed by `stubs/replay.cpp` |
| Heart rate (`hr`) | always connected, reads the recording (`stubs/device.cpp`) |
| Oar sticks (Bluetooth) | the firmware's own `src/oars.cpp`, fed packets by `stubs/replay.cpp` |
| Camera (`camera`), I2C lock | report nothing connected (`stubs/device.cpp`) |
| Real-time clock, system load | `stubs/device.cpp` |
| Wi-Fi, account and Strava, OTA, map download and tiles, oar updater | offline (`stubs/network.cpp`) |
| SD card: logger, recordings, review, NVS backup | none; a recording is only a number, trainings are kept in memory (`stubs/storage.cpp`) |
| SD card: `/map/*.rmap` | the real `map_data.cpp` reads `maps/tromp.rmap`, bundled by the Makefile as `/map/tromp.rmap` (`mapfs/SD_MMC.h`, read-only) |
| Restart and Power off in the tablet's menu | the page starts a fresh tablet |

The real firmware modules in the build are listed in `FIRMWARE` in the Makefile.

## Keeping it building

When a firmware change adds a hardware or network dependency, the demo fails to link (or compile) and says
which symbol is missing. Add that call to the matching file in `stubs/`, or a header to `shim/`. A module
that needs only portable code goes in `FIRMWARE`. Changes to `ui.cpp` itself should not be needed.

## The page

`web/index.html` is laid out at exactly 1280 x 720 CSS pixels (a window of another size scales that stage), with
the tablet's screen above a control strip: pause/play, restart, 1x/2x/4x, EN/NL, day/night, the firmware version
and the OpenStreetMap credit that the ODbL asks for. The map screens also draw "(c) OpenStreetMap". Touch runs
on the visitor's clock, so a click is still a click at 4x. Choosing a language or a theme on the tablet itself
(the menu's theme button, the EN/NL button on the coaching screens) updates the strip.

The demo menu leaves out Sessions and Settings: `OPENROWCOACH_DEMO` in `src/navigation.h` switches them off for this
build only. The Home corner shows the map (`PIP: MAP`). Camera, Wi-Fi, Bluetooth, OTA and SD writes do nothing.

## Embedding

The analysis site loads the page in an iframe and speaks the protocol in the Analysis repository's
`docs/tablet-demo-protocol.md`; `web/embed.js` is the player's half: `ready`, `session`, `loaded`, `error`, `prefs`.
It accepts messages only from `window.parent`, only when the embedding page's origin (`location.ancestorOrigins[0]`,
or the referrer in Firefox) is `https://openrowcoach.com` or a local `http://localhost` / `http://127.0.0.1`
server, and it posts only to that origin. Anywhere else the page just runs the tablet on its own.

The page hands the recording's CSV files (`_imu`, `_seconds`, `_oars`, `_oarlive`, `_info`) to
`demo_load_session(format, imu, seconds, oars, oarlive, info)` (see "The recording" below).

`src/training_ui.cpp` redraws the Training screen when the view changes, so the results appear by themselves when
a training ends; on the device that screen only redrew on a touch.

## The recording

`stubs/replay.cpp` plays a recording through the firmware's own code, one 10 ms loop pass at a time (the IMU
rate), before the firmware modules read the sensors:

| Recording file | Goes to |
| --- | --- |
| `_imu.csv` (accelerometer, gyroscope, GPS speed) | `imu::step()`, the body of the IMU task: stroke detector, speed fusion, live state |
| `_imu.csv` GPS speed and `_seconds.csv` positions | `gps::demoFix()`, which calls `publishFix()`: a fix wherever the receiver's speed changed (10 Hz), the position interpolated between the seconds |
| `_seconds.csv` heart rate | `hr::get()` of the demo |
| `_oarlive.csv` and `_oars.csv` | `oars::demoIngest2()`, which calls `ingest2()`: version 2 packets of every stick, on the seat and side the files give (no `side` column: one single oar per seat), with the strokes announced after each finish, as the sticks do |
| `_info.csv` | the start time of the recording (optional) |

`_strokes.csv` is not read; it is what the tablet computed from the rest, and
`replay_check.mjs` compares the demo's own results with them.

- **Before the first frame** the recording is played once with no screen, so the stroke detector has settled and
  the tiles and the oar screens have values. The recording itself starts at its beginning when the splash gives
  way to Home. `demo_set_settle(0)` (before `demo_init`) skips this and starts cold, as the tablet did.
- **The loop.** S0063 is a race in a quad with a stick on all eight sculls. The bundled part is 57.93 s long and cut
  by `cut_recording.py` in the recovery, where every oar is within 4 degrees of where it was at the start, so the
  rowing goes on across the join. The boat is put back at its start. The distance up to the last fix is kept and the
  step back is not counted (`gps::demoFix(..., jumped)`), so the distance, the time and a running Training go on.
- **Even motion.** Packets arrive as recorded, about 20 a second with gaps. `showOars()` moves the drawn oars along
  a curve through those readings, and the Crew screen is drawn once for every picture of the page. Strokes and
  timing come from the packets only.

## C API (WebAssembly exports)

Strings are UTF-8 pointers in the wasm heap; `demo.ccall(name, "number", [...types], [...args])` with type `"string"` copies them for you.

| Function | |
| --- | --- |
| `demo_format()` | the data format of the recording files this build reads: 1 (`docs/tablet-demo-protocol.md` of the analysis site) |
| `demo_load_session(format, imu, seconds, oars, oarlive, info)` | replaces the recording with card files given as text: `_imu.csv`, `_seconds.csv`, `_oars.csv`, `_oarlive.csv`, `_info.csv`. `oars` and `oarlive` may be empty for a recording without sticks, `info` may be null. Plays it once with no screen and leaves it at its start. Returns 0, -1 for a format this build does not read, -2 for a file it cannot read; `demo_error()` says why. The firmware's state is kept (a running Training, the distance since the start), so load before starting one |
| `demo_error()` | the message of the last failure |
| `demo_set_settle(passes)` | silent passes before a recording starts: 1 by default, 0 for a cold start |
| `demo_metric(id)` | readings: 0 strokes, 1 average rate, 2 distance and 3 time of the Training or row, 4 heart rate, 5 position in the recording (s), 6 passes completed, 7 recording length (s), 8 and 9 boat latitude and longitude, 10 stroke rate now, 11 metres travelled since the start, 12 recording state (0 ready, 1 running, 2 stopped), 13 Training (0 none, 1 running, 2 finished), 14 what is left of its effort |
| `demo_oar_metric(seat, id)` | 0 online, 1 strokes, 2 angle now, 3 angle drawn when the crew is lined up, 4 catch and 5 finish angle of the last stroke, 6 its arc, 7 its catch against the stroke seat (ms), 8 a sculling seat, 9 and 10 port and starboard online, 11 and 12 their drawn angles |

The bundled recording is `data/S0063_60s_*.csv` and is loaded by `demo_init()`, so the demo runs standalone. The
recording belongs to the analysis site; this is a copy for the standalone player.

## CI and publishing

- **Every pull request** (`.github/workflows/demo.yml`, using `.github/actions/build-demo`): builds the demo with
  Emscripten 7.0.5 and the pinned libraries, runs `make test`, then `tour.mjs` in headless Chrome. The tour visits
  Home, Map, Training (the list, a program, a running lead-in and first effort) and Oars, and fails when a screen
  draws blank or the same as the screen before, when a tap does not change the screen, when the map shows no
  water, when a training does not start, when the four sticks are not online, when the tablet's clock stops, or
  when the page logs an error or a request fails. The screenshots are the `demo-tour-screenshots` artifact, the
  results go to the job summary and a pull request comment.
- **Every device release** (`.github/workflows/release.yml`, job `demo`): the same build from the release commit
  with `FW_VERSION` taken from the tag (`v1.2.3` shows as `v1.2.3 (abc1234)`), the same tour with
  `--expect-version`, and then the publish job runs `tools/stage_pages.py`, which puts the player in the Pages
  site at `/demo/` beside the installer: https://fusiscaesar.github.io/Open-Row-Coach/demo/. A demo that does not
  build or tour fails the release before anything is published, because Pages replaces the whole site and a release
  without `/demo/` would break the pages that embed it.
- **Pinned libraries.** `M5GFX_REF`, `M5UNIFIED_REF` and `TINYGPS_REF` in the Makefile. `platformio.ini` does not
  pin them, so the firmware takes whatever is current when it builds; move the pins when the firmware needs a newer
  M5GFX, or when the demo fails on a new one. `M5GFX_SRC` and the like still win, and the Makefile still prefers
  PlatformIO's own copies under `.pio/libdeps/` when they exist.

Run the tour yourself: `npm ci && make && node tour.mjs` (needs Chrome; `CHROME_PATH` picks the binary). The
screenshots and `summary.md` go to `build/tour/`.
