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
make deps     # once: clones M5GFX, M5Unified and TinyGPSPlus into build/deps
make          # build/dist/{index.html,demo.js,openrowcoach_demo.js,openrowcoach_demo.wasm}
make test     # runs the build in Node (Home draws, taps, language and theme) and checks the message protocol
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
  shim/             host versions of the platform headers (Arduino, M5Unified, FreeRTOS, Preferences, ...)
    m5_shim.cpp       virtual clock, touch, the single-threaded task stand-in
  stubs/            stand-ins for firmware modules that need hardware, a network or an SD card
  mapfs/            a read-only SD_MMC for src/map_data.cpp, so it reads the bundled /map/tromp.rmap
  web/              the page: index.html (controls), demo.js (runs the tablet), embed.js (postMessage protocol)
  smoke.mjs         Node check used by `make test`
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
| IMU, GPS, heart rate, camera (`imu`, `gps`, `hr`, `camera`) | report nothing connected (`stubs/device.cpp`) |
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
`demo_load_session(format, imu, seconds, oars, oarlive, info)`. Until the recording input lands,
`stubs/session_stub.cpp` accepts format 1 and does nothing; the real `demo_load_session` replaces it (the symbol is
weak) and the stub file is then deleted.

Without a recording the tablet has no strokes: Training can be chosen and armed but does not start rowing, and OARS
stays off because no oar sensors are paired. Not done yet: scripted tours and CI.

`src/training_ui.cpp` redraws the Training screen when the view changes, so the results appear by themselves when
a training ends; on the device that screen only redrew on a touch.
