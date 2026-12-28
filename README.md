<p align="center">
  <img src="branding/logo.svg" alt="OpenRowCoach" height="72">
</p>

# OpenRowCoach Devices

This repository contains Tab5 and StickS3 firmware, the USB installer,
hardware designs, maps and device tools. For the website, server, session
replay and offline analysis, use [OpenRowCoach Analysis](https://github.com/FusisCaesar/Open-Row-Coach-Analysis).

An open-source, SpeedCoach-style rowing monitor with stroke analysis. It is not
tied to one device: today it runs on an M5Stack C145 (ESP32-P4), and other
ESP hardware can follow. On OpenRowCoach, stroke rate comes from the built-in
BMI270 accelerometer; split, distance and distance per stroke come from a GPS
unit on the Grove port; heart rate from any Bluetooth chest strap or a Garmin
watch broadcasting HR. The built-in camera looks toward the bow, offline
waterway maps sit on the microSD card, and every session is logged there for
on-device review. Runs standalone.

![Home screen](shots/main.png)

## Hardware

| Part | Notes |
| --- | --- |
| M5Stack C145 or K145 | 1280×720 display, BMI270 IMU, microSD, battery, camera, Bluetooth, 2.4 GHz Wi-Fi, battery-backed clock |
| M5Stack Unit GNSS / GPS v1.1 (ATGM336H-6N, AT6668) | plug into **Port A** (red Grove, G53/G54) |
| microSD card | FAT32 (exFAT is not supported); the `F`/`Y` serial command formats it on the device |
| Heart rate (optional) | BLE chest strap or a Garmin watch with Broadcast Heart Rate; ANT+ is not supported |
| Waterproof case / phone mount | OpenRowCoach is not water resistant |

The firmware switches the Grove 5 V output on and turns Port A into a UART. It
scans 115200/9600/38400/57600 baud and both pin orders, so the unit works with
a standard Grove cable. Once found it configures 10 Hz updates (AT6668 /
CASIC commands, with u-blox and MTK fallbacks) and only RMC + GGA sentences.

Mounting: any orientation works. The detector finds the boat's forward axis by
itself (largest horizontal acceleration) and works out which way is forward from
the shape of the stroke, or from GPS once you are moving above 1 m/s. After about
half a minute of that, forward is held as a direction in the unit's own frame: the
surge is measured along it and nothing else, so a sideways push is not counted as
a forward one, and the sideways acceleration is kept apart (see sway below). Mount it
rigidly: a wobbly holder adds noise that looks like strokes. **Rotate screen 180**
in Settings if the case is mounted the other way up.

## Building and flashing

### Flash from your browser

Chrome or Edge on a computer, and a USB-C cable that carries data.

1. Open the [install page](https://fusiscaesar.github.io/Open-Row-Coach/).
2. Plug OpenRowCoach into the computer.
3. Press **OpenRowCoach (original, tested)** for the earlier hardware (chip revision below 300), or **OpenRowCoach newer revision (experimental)** for chip revision 300 or above. Choose the port when the browser asks.
4. If no port appears, hold the boot button while resetting OpenRowCoach, then try again.
5. If the screen stays black, flash the other button. A wrong pick can be flashed over.

The same page flashes an [oar sensor](#oar-sensors-experimental): plug in a StickS3 instead of the Tab5 and press **Oar sensor (StickS3)**. Use the same release for the Tab5. Existing sticks need this USB step once to enable [remote control and wireless updates](#manage-sticks-from-the-tab5).

The page asks whether to erase the tablet. Erase on a first install. Leave the data in place when you are updating and want to keep the saved Wi-Fi network, the paired heart-rate sensor, and the stroke and display settings. Maps and session logs sit on the microSD card and are left alone either way.

### Build it yourself

PlatformIO with the [pioarduino](https://github.com/pioarduino/platform-espressif32)
platform `55.03.313` (Arduino core 3.3.13, ESP-IDF 5.5.6) and the `m5stack-tab5-p4`
board. `tab5` targets the pre-rev3 ESP32-P4 silicon. `tab5x` keeps that board
and links the rev3 libraries for chip revision 300 and above. The
camera library (`ESP_Video`) needs Arduino core 3.3.11 or later.

```powershell
$env:PYTHONIOENCODING='utf-8'; $env:PYTHONUTF8='1'   # esptool prints non-cp1252 characters
python -m platformio run -e tab5 -t upload --upload-port COM10
```

Environments:

- `tab5` is the real firmware for the original OpenRowCoach (chip revision below 300). This is the build on the install page that has been used.
- `tab5x` is the same firmware for chip revision 300 and above. It has not been run on hardware. The install page offers it as the experimental button.
- `tab5_sim` generates synthetic rowing (20 → 32 → 20 spm over 2 minutes, device
  tilted 35 degrees) and a synthetic GPS track, so the whole pipeline can be tested
  at a desk. The top bar shows a `SIM` badge. It is not on the install page.

Windows notes:

- `platformio.ini` sets `core_dir = C:/pio` because the ESP32 Arduino libraries
  nest deeper than Windows' 260-character path limit. Delete that line if long
  paths are enabled or you build on Linux/macOS.

### Releasing

The install page is built and deployed by `.github/workflows/release.yml`, which
runs on a `v*` tag or by hand (`gh workflow run release.yml --ref main`). It
builds four factory images (`tab5`, `tab5x`, `sticks3`, `sticks3_cal`) and
attaches them to tagged GitHub releases. The browser installer offers all four
as split images so users can retain settings. Only the standard `sticks3` gets
a signed sensor OTA package.

Write the user-facing changes for that release in `web/notes.json`, in English
and Dutch. The tablet shows that list before an update and once after it
restarts. The installer page and the GitHub release use the same English list.

Both the tag and the site need the same build, and the GitHub Pages environment
only accepts deployments from refs it allows: `main` and `v*` tags. If that
policy is ever narrowed to `main` alone, the tag run builds the release but its
deploy job is refused before it starts, and the site silently stays on the old
build. A tagged release and a manual run from `main` both have to be done when
that happens. Check the version in
[manifest-sticks3.json](https://fusiscaesar.github.io/Open-Row-Coach/manifest-sticks3.json):
it reads `dev-<commit>` for a manual run, or the version number for a tag, so a
`dev-` value on a release means the site is not showing that release.

The workflow sets `PLATFORMIO_CORE_DIR` instead of editing `platformio.ini`.
Editing that tracked file would leave the checkout dirty, and `stick/version.py`
would then report the build as `<commit>+` (built from uncommitted changes) even
on a clean build.

For sensor OTA, configure the [release signing key](docs/oar-signing.md) **before**
shipping the first USB firmware. The public key must be in the Tab5 and the
standard StickS3 builds. A build without it supports controls but cannot install
sensor updates. Do not distribute a development build as the USB bootstrap.

## Using it

### Tablet status and firmware recovery

The header shows heart rate, GPS, Bluetooth, Wi-Fi and battery, from left to
right on the right side, including during setup. The heart-rate icon appears only
while a sensor is connected. GPS stays gray until there is a fix, and Wi-Fi stays
gray until it is connected; both turn black once they are active. While Wi-Fi owns the radio, the tablet pauses scanning
and disconnects heart rate without forgetting the sensor. Close the Wi-Fi or map
download screen to resume BLE; background transfers release Wi-Fi automatically.
Do downloads before rowing.

Under **Settings → System**, **Check** looks for newer firmware. When an update
is available, the tablet lists what changed in that release before **INSTALL**.
After the restart it shows the same list once. **Reinstall
current** checks the running image and copies that exact build to the other
slot offline. This overwrites the old rollback image. **Roll back to previous**
boots the other slot if it contains a different, valid OpenRowCoach image.
This is the firmware on the tablet, not necessarily the preceding GitHub tag.
Tap the same recovery button twice within four seconds. Stop recording first
and keep the tablet powered until it restarts.

### First start

After the OpenRowCoach splash, tap **Sign up or sign in**. OpenRowCoach tries
your saved Wi-Fi network first. Otherwise, choose a 2.4 GHz network and enter
its password. Enter your email and the six-digit code from your inbox. The
first sign-in creates your account. **Resend code** appears after 30 seconds.
If you're already at the water, **Row offline** takes you to the heart rate
check without an account. You can sign in later under Settings → ACCOUNT.

The welcome screen uses the name from your profile at sign-in. If there's
no name saved (including after upgrading an already signed-in tablet), type
the name you'd like to see or tap **Back** to skip. You can change this
greeting under Settings → ACCOUNT → **EDIT NAME**. It's local to the tablet.

Put on your strap or turn on heart rate broadcasting on your watch.
OpenRowCoach looks for your saved sensor and shows its name and live reading
when available. Tap **Pair sensor** to find one, or **Pair another** to
replace a saved sensor. You can choose a mode without waiting for a reading.

On the welcome screen, tap **Standard mode** for Home, Map and Sessions,
or **Advanced mode** to add Efficiency, Stroke, Plot and (when an oar sensor
is paired) Crew. Both modes record the same data. The first choice waits for
you. On later starts with a saved name and account, OpenRowCoach continues in
your last mode after 10 seconds. Tap either mode to start sooner or switch.

### Startup session check

When signed in, OpenRowCoach checks your SD recordings against your own uploads
in the analysis app over Wi-Fi. The upload page uses the same choices as
Sessions: tap **ALL** or the sessions you want, pick the team, boat and rowers,
then **UPLOAD**. **REFRESH** checks again. **STOP AFTER THIS** finishes the
current upload and leaves the rest for later. Tap **Go to Home** to skip the
check or the offer and row offline.

**CLEANUP** opens the same cleanup page as Sessions. **SHORT SESSIONS** removes
recordings under 30 seconds, including any you have not uploaded. **ALREADY
UPLOADED** removes sessions already stored in the analysis app. Confirm with
**DELETE FROM SD CARD**. Copies in the analysis app stay. Cleanup works offline
for short sessions.

### Navigation

The arrows at the bottom right cycle through the screens in your chosen mode.
In Standard the order is Home, Map, Sessions, then Home again. In both modes,
**Training** also opens from **TRAINING** on Home while no session is running.
**Settings** opens from the swipe-down menu. Tap **BACK** to return.
**Maps** is opened with **MAPS**
under the Map screen between sessions. **GPS diagnostics** opens from the GPS icon in the top bar, or
from **OPEN** on Settings → Sensors. **SEGMENTS** under the map opens the
course list, with a **TARGETS** tab for the target list. **BACK** returns to the screen you came from. Maps, GPS
diagnostics, the course list and the oar seat list are not part of the cycle.

| Screen | Content |
| --- | --- |
| Home | eight metric tiles you can rearrange; optional camera or map picture-in-picture |
| Map | offline waterway map with your position, heading, track, targets and segments |
| Efficiency | metres per stroke against rate, efficiency score, rec:drive / check / bounce, coaching hint |
| Stroke | one stroke split into catch, drive, finish, run and approach, against acceleration and GPS speed, with one coaching hint |
| Crew | experimental: oar angle and catch / finish timing of every seat against the stroke seat (only with oar sensors paired) |
| Plot | last 6 s of surge acceleration with catch, finish and threshold; IMU diagnostics |
| Settings | **STROKE**, **DISPLAY**, **SENSORS**, **WIFI**, **ACCOUNT** and **SYSTEM** tabs |
| Sessions | recordings on the card: review, rename, delete, upload and cleanup |
| Training | hands-free programs: lead-in countdown, targets, recovery and a result for every effort (see [Training](#training)) |
| Maps | download a library water, draw an area, or manage maps on the card |

### Buttons and sessions

Tap **START** to start a session and **LAP** to split a lap. To end the
session, tap **STOP**, then tap the red **CONFIRM** button in the same spot
within four seconds. **RESET** works the same way, only while stopped. A tap
elsewhere cancels the pending confirmation and acts on the new tap as usual.

On the Map screen, **MAPS** and **SEGMENTS** take the second and third buttons.
On Home, the second button is **LAP** during a session and **TRAINING** otherwise.
The third button is **RESET** after a stop, and **OARS** when there is nothing
to reset and oar sensors are paired. **OARS** opens the Crew screen.
On Crew, **BOAT** opens the boat picker, **SEATS** opens seat setup, and
**SENSORS** opens the advanced sensor list. On Sessions, **UPLOAD** opens the
upload picker, **CLEANUP** removes short or already uploaded recordings from
the card, and **RELOAD** refreshes the list. **START** stays on the first button.
The fourth button is **PIP** on Home and map orientation on Map. On Efficiency
and Stroke, tap **CLEAR** then **CONFIRM** to clear that screen's reference.
On Stroke, **CREW** sits beside **CLEAR** and still takes a single tap.
The arrows go to the previous or next screen. To return directly to Home,
swipe down and tap **HOME**. Screens outside the cycle show BACK instead.

**Overview menu.** Swipe down from the top bar (about 2 cm) to open it. The top
half has a tile for each screen in your mode and one each for **Training** and **Settings**
(up to nine tiles, in two rows), each with an icon and a short name. Tap a tile to go there. The bottom half has quick
settings, each with an icon: theme (light / dark), brightness (`-` and `+`), heart
rate and Shelly button (PAIR, or FORGET once paired, with the device name) and
restart and power off (tap twice, the second tap, which reads CONFIRM, within a few
seconds confirms, as in Settings). Close it by swiping up,
tapping the top bar, an empty spot or CLOSE.

Stroke rate and split run before START. Distance, time, averages, the GPS track
and logging run only during a session. Without a card the session still runs on
screen (`RUNNING (no SD)`); the Plot screen says it is not recording.

A **LAP** press freezes the previous piece in a banner for a few seconds (time,
distance, average split and rate, and average heart rate if you have a sensor).
Laps are stored in `_laps.csv` and become laps in the TCX export.

### Top bar

- **Left:** local clock in a large bold font, then `READY`, `REC S####` while
  recording, `STOPPED`, or `RUNNING (no SD)`. `SIM` appears beside the clock on a
  simulation build.
- **Centre:** a lap banner, a race notice, or a short hint (for example after
  pairing). Empty while idle with a GPS fix.
- **Right:** icons, from the right: battery, Wi-Fi, Bluetooth, GPS, and heart
  rate when a sensor is connected. GPS is gray until there is a fix. Wi-Fi is
  gray until it is connected. Tap the GPS pin to open diagnostics. Settings →
  Sensors has the same **OPEN** button. The battery icon shows the charge fill.

Dates and times on screen are local (`cfg::TIMEZONE`, Amsterdam by default). Log
files are UTC. The battery-backed clock is set from internet time whenever Wi-Fi
is connected and from the GPS once it has a fix, and keeps time while OpenRowCoach
is off.

### GPS

Tap the GPS icon in the top bar, or **OPEN** on the GPS row in Settings → Sensors.
The page is the same tile layout as the Home screen.

| Tile | Shows |
| --- | --- |
| GPS | `FIX`, `SEARCHING`, `SCANNING` or `NO LINK`. The corner is the Grove pin and baud |
| SATELLITES | satellites used |
| HDOP | horizontal accuracy. A fix needs HDOP at or below 4, and at least 4 satellites |
| SPEED | m/s, once there is a fix |
| COURSE | degrees |
| TIME | GPS time of day, UTC |
| SIGNAL | update rate. The corner says `bad` if checksums are failing |
| POSITION | last accepted latitude and longitude |

Indoors the module can be powered and talking (`GPS on, searching`, 0 satellites,
HDOP 25.5) while the fix LED stays dark. That LED blinks only once the receiver
has a lock. Put the unit by a window or outside; a fix needs a clear view of the sky.

### Home screen

Eight tiles. Tap the right half of a tile for the next metric, the left half
for the previous; the layout is remembered. The
same eight slots are used in every layout, so the four big Home tiles are the
same four as the strip above the Map and full-width PIP. Duplicates are allowed.

Default layout: split, rate, distance, time on top; dist/stroke, avg split,
heart rate, rec:drive below.

| Tile | Unit | Notes |
| --- | --- | --- |
| SPLIT | /500m | GPS speed over the last 3 strokes; live before START |
| RATE | spm | IMU, average of the last 3 strokes; live before START |
| DISTANCE | m | this session |
| TIME | | this session |
| DIST/STROKE | m (`m*` with fusion on) | last stroke |
| AVG SPLIT | /500m | this session |
| AVG RATE | spm | this session |
| STROKES | | this session |
| HEART RATE | bpm | orange `--` while there is no reading |
| AVG HR | bpm | this session |
| REC:DRIVE | SLOWER / GOOD / QUICKER | recovery ÷ drive, see below |
| SPEED | m/s | GPS speed over ground |
| DTT | target or segment name | metres to the selected target. With a segment this is **DTS** (to the start line) until the boat crosses it, then **DTF** (still left along the points). `--` until one is selected and a position is known |
| TTT | target or segment name | that distance at the current speed (**TTS** / **TTF** for a segment). `--` when nearly stopped |
| FINISH | target or segment name | that distance at the session average split. Before a segment's start line the label is **START**. `--` until the session has an average |
| STROKE | drive / recovery s | the stroke analysis graph of the Stroke screen: acceleration with the phase bands, and in a big tile the boat speed and a time scale below it. Small tiles show the acceleration only |
| OARS | seats online | the oar sensors: the oar angles live, and per seat how late the catch and finish are compared with the stroke seat, plus the arc. The header has how far apart the crew is. A small red or orange dot on a seat is a low stick battery. Small tiles show a dot per seat on a line for the catch and one for the finish. Shows "No oar sensors paired" without sticks |

The last two are pictures and fit best in the big tiles. They are at the end of the list, so tap the left half of the
first tile (**SPLIT**) to reach **OARS**, and again for **STROKE**.

![Stroke and oars tiles](shots/tiles_stroke_oars.png)

**PIP** cycles the picture-in-picture pane through **OFF**, **CAMERA** and
**MAP**. Tap the pane (not a metric tile) to switch between picture-in-picture
(pane top left, first two tiles big beside it) and full width (first four tiles
in a strip above it).

- **CAMERA** shows the built-in camera, which looks past the rower towards the
  bow. It runs only while shown, at about 20 fps, and stops on the other screens.
  The image is mirrored by default, like a rear-view mirror; turn that off in
  Settings. Flip display also flips the image so it stays upright.
- **MAP** shows the same offline waterway map as the Map screen. The PIP map
  always follows the boat; pan and locate are for the full map.

![Map in picture-in-picture](shots/main_pip_small.png)

### Shelly BLU button (remote)

A **Shelly BLU Button Tough 1 ZB** (or any Shelly BLU Button) works as a remote
you can reach while rowing. It never connects: OpenRowCoach only listens to its
Bluetooth broadcasts (BTHome), so there is no pairing in the Bluetooth sense and
it works next to the heart rate sensor. In the Shelly app, leave the button in
its default mode with **encryption off**; encrypted packets are ignored.

Register it in Settings, DISPLAY tab: tap **PAIR** on the Shelly button row and
press the button once within 15 seconds. **FORGET** removes it.

| Click | Action |
| --- | --- |
| Single | Next screen (BACK on screens outside the cycle) |
| Double | Previous screen |
| Triple | Picture-in-picture: off, camera, map (goes to the Home screen first) |
| Long press (release after about a second) | Start a session, or stop it when one is running |
| Keep holding (about 4 seconds, no release) | Reset a stopped session, like RESET then CONFIRM on the touchscreen |
| Double click, then hold | Home screen |
| Triple click, then hold | Stroke screen (Advanced only) |

The serial monitor logs every event (`[remote] ...`). Do not click five times
quickly: that puts the button into Zigbee pairing mode. Over serial, `1` to `7`
simulate single, double, triple, long, double long, triple long and hold.

### Heart rate

Any Bluetooth heart rate sensor works: a chest strap (Polar H10, Garmin HRM,
Wahoo TICKR, ...) or a Garmin watch with **Broadcast Heart Rate** switched on
(controls menu, or "broadcast during activity" in the sensor settings), so you
can keep recording on the watch too.

In Settings, tap **PAIR** on the heart rate row while the sensor is on and
close by; the strongest one in range is saved. OpenRowCoach reconnects to it by
itself at every start and whenever it drops out. **FORGET** removes it, after
which you can pair another. A hint at the top confirms the name, or that none
was found.

Heart rate is a tile you can put anywhere (it starts in the bottom row). The
heart-rate icon in the top bar appears only while the sensor is connected. The
lap banner and session review add average and maximum heart rate.

A chest strap reads much more reliably than a watch while rowing: grip tension
and wrist flexion make optical wrist readings lag or drop out at high rates.

### Map screen

The Map screen draws an offline vector map of the waterways around you, built
from OpenStreetMap data (see [Offline maps](#offline-maps)). Water areas and
canals are blue, bridges grey, locks and clubs red, weirs brown, piers grey.
Your boat is the yellow triangle; the current session's track trails behind it
in orange. Dark mode uses a dark map (dark land, deeper water, light labels)
so it does not glare; light mode is the paper map. The scale bar is bottom-left
and the OpenStreetMap credit bottom-right. A red north arrow shows unless north
is already up.

- The **HEAD UP** / **BOW UP** / **NORTH UP** control cycles what is at the top
  of the map: the direction the rower looks (stern), the direction of travel
  (bow), or north. During a session it is an icon the same size as the zoom
  buttons (boat head-up, boat bow-up, or a compass for north-up); otherwise it
  is the fourth button under the map.
- The **+** / **−** buttons bottom-right zoom in and out (100 m to 3.2 km
  across the view). During a session they are double size so they are easier to
  hit.
- Drag the map to look ahead. A locate button appears to the left of **−**
  while the map is not following the boat; tap it to centre back on your
  position. Leaving the Map screen, leaving full-width PIP, or tapping locate
  resumes follow. Opening the target or segment list does not.
- **Hold** a point on the map to drop a target there. On a named map it is
  saved as `Map name - T1`; otherwise just `T1`. It is selected immediately and
  drawn with a line from the boat. **SEGMENTS** under the map opens the course
  list; the **TARGETS** tab shows the target list. Tap a row to
  select it (tap again to clear), **RENAME** changes the name, **DELETE**
  asks for a second tap before it removes it. The **DTT**, **TTT** and **FINISH** tiles follow the selected target.
- **SEGMENTS** joins points into a course. **NEW** opens the map: tap to drop
  each point and it is connected to the one before. The first is the start,
  the last is the finish, and any in between are via points. Tap an existing
  target to use that one. Drag a point to move it. **UNDO** removes the last
  point, **SAVE** keeps the course; leaving the map discards the new points.
  On a named map the segment is saved as `Map name - S1`. The distance is the
  path along those points, not the straight line from start to finish.
  Selecting a segment is for navigation only. It draws the course and its name on the map, and a start line
  through the start pin, square to the first leg and 40 m to each side. The
  points stay put while you look. **EDIT** on the map arms them: drag a point
  to reposition it (a point shared with another segment moves there too). Before
  the boat crosses the start line the distance tiles count down to it (**DTS**).
  Afterwards they follow what is left along the points (**DTF**). A finish line
  crosses the last pin, square to the last leg, the same 40 m to each side, drawn
  in red.

  **Racing a segment:** with a GPS fix and no recording in progress, approach
  the start from behind. Within 100 m, **RACE NEARBY** shows the course and
  distance on the rowing screens. Tap **ARM RACE** for this attempt or **SKIP**
  to dismiss it. Ignoring the prompt never starts a recording.

  **RACE ARMED** means the next valid crossing starts the race. The four main
  cards temporarily show split/500 m, rate (spm), distance to start (**DTS**)
  and estimated time to start (**TTS**). Tap **CANCEL RACE** to disarm.
  Leaving the start area, losing the GPS fix, leaving the rowing screens or
  waiting five minutes also disarms it.

  Row across the line in the course direction to start. A red **RACE** badge
  appears and the countdown switches to distance and time to finish (**DTF**
  and **TTF**). Crossing the finish line stops and saves the race under the
  segment name. Tap **DONE** to close the result. Your normal cards return
  when the race ends or is cancelled. Each attempt needs fresh confirmation.
  In the list those actions are large icons, the same size as on Settings: a
  course to **EDIT** which targets are included and their order, two pages to
  **COPY** the same course or the points in opposite order, a pencil to
  **RENAME**, and a trash can for **DELETE**, which asks for a second tap
  before it removes the segment.
  Deleting a target drops it from
  every segment.

The map follows your GPS fix and automatically switches to whichever uploaded
map file covers your position (up to 24 `.rmap` files on the card). Between
sessions, **MAPS** under the map opens the download screen. **ON CARD** there,
tap a map to show that one instead: it stays on screen, centred, so you can
drop targets and build segments on it. The locate button returns to following
the boat, and to whichever map covers your position.

![Map screen](shots/map_screen.png)

### Rhythm and efficiency

**REC:DRIVE** is recovery time divided by drive time, averaged over 5 strokes.
The target follows the stroke rate: about 2.5 at 20 spm, falling to about 1.3
at 34 spm (a long, calm recovery at low rates; at race pace the recovery has to
shrink). Within 15% of the target the tile is green with **GOOD**; below it,
orange **SLOWER** means you are rushing the slide; above it, **QUICKER** means
the recovery drags. Red means more than 30% off. If your coach wants a
different rhythm, shift the whole target up or down in Settings (−0.8 to +0.8).

The **Efficiency** screen compares each stroke with your own best in this
session at the same rate:

- The chart plots metres per stroke against stroke rate. The blue line is your
  best (3-stroke average, so a single GPS jump does not count), the big dot is
  now. The thin curves are lines of equal split: getting the same split at a
  lower rate means longer strokes, so aim to push your best line up and right.
- **EFFICIENCY** is your current distance per stroke as a percentage of that best
  (it needs about 5 strokes at a rate before it scores).
- The gauges show recovery:drive against its target band, and check and bounce
  against your usual values in this session (lower is better).
- The line above the buttons gives one hint, in order of priority: rhythm,
  then a rough slide (check), then stroke length.

Wind and current change distance per stroke, so the best line is per session:
it clears when you start a new session. Tap **CLEAR** then **CONFIRM** to clear
it after turning into the wind. **EN** or **NL** at the top right of the panel switches the
coaching text on this screen and on Stroke. It stays until you tap it again.

![Efficiency screen](shots/efficiency.png)
![Efficiency screen in Dutch](shots/efficiency_nl.png)

### Stroke screen

The **Stroke** screen splits the stroke you are rowing into five phases and compares the last few strokes with your own best at the same rate.

The chart is one stroke, from just before the catch to the next one. The top line is the hull acceleration, averaged over the last five strokes, with your reference stroke drawn behind it. The bottom line is the speed through the stroke, built from that acceleration and set to the GPS speed of the stroke; the GPS speed itself is the dots, so the two can be read against each other. The receiver reports speed late, from 0.1 to 0.6 s depending on the outing, so each dot is drawn that much earlier than it arrived; the last part of the stroke has no dots yet. The device measures the delay while you row (see below) and starts at 0.35 s until it has. A green line marks the catch and a cyan line the finish, as on the Plot screen.

The shaded bands are the phases:

- **Catch.** The dip as the blade goes in: how long it lasts, how deep it is, and how much speed it costs from the catch on.
- **Drive.** The push: the speed it adds, and whether the peak comes early or late.
- **Finish.** The release: how fast the push dies away, and any dip as the blade comes out.
- **Run.** The glide: how evenly the boat runs (the scatter of the acceleration around a straight line, lower is steadier), and when the speed peaks.
- **Approach.** The run-in to the next catch: how long before the catch the boat starts to slow, and the speed that costs. The chart starts 0.4 s before the catch, and the slowing there is drawn in the approach colour, because it belongs to the stroke before.

With a crew, the catch also counts its notches: separate dips inside the catch, where the curve comes back up by 15% of the depth before going down again. One is a clean catch. Ripple on the way down does not count.

The line above the buttons gives the one most useful hint. In order: catch together, dip later, a quicker catch, push harder, build the drive earlier or hold it through, then a cleaner release. With nothing to correct it says the stroke matches your reference.

**CREW** sets the boat to 1, 2, 4 or 8. With one rower a wide catch is worded as your own entry, because a single sensor on the hull cannot tell a slow blade from rowers out of time. With more than one it is worded as catching and finishing together: it can say the crew is not together, not which seat. Tap **CLEAR** then **CONFIRM** to clear the reference without changing crew size.

The reference is this session only. A stroke counts as one of your best when its distance per stroke is within 5% of your best at that rate on the Efficiency screen; until then the comparison is your usual stroke at that rate. It clears when a new session starts.

**EN** or **NL** at the top right of the panel is the same switch as on Efficiency. Dutch uses the words a crew hears on the water: inpik, haal, uitpik, oprijden. The screen font has no accents. Another language is a column in `src/i18n.cpp`.

![Stroke screen](shots/stroke.png)
![Stroke screen in Dutch](shots/stroke_nl.png)

### Plot screen

The last 6 seconds of forward acceleration (surge), with the adaptive catch
threshold in red, a green line at each catch and a cyan tick at each finish.
Between strokes the red line drops for the short window in which a missed catch
can still be filled in.
Use it to see whether the detector is catching real strokes or bouncing on
chop.

Two rows under the chart show IMU sample rate and overruns, the learned axis
and sign, RMS and threshold, skew, live rate, stroke count, check and bounce,
GPS speed, fused speed (or `(off)`), and log drops. While a session records it
says `REC S####` and `raw IMU 100 Hz` if raw logging is on; without a card it
warns that nothing is being written.

![Plot screen](shots/plot.png)

### Oar sensors (experimental)

Fit one M5Stack StickS3 per measured oar. In sculling, fit port, starboard or
both at each seat. OpenRowCoach accepts **eight sticks in total** across eight seats:
a fully paired quad, a sweep eight, or a mix of single and paired scullers.
Each stick works out its own oar angle and strokes from its IMU and
broadcasts them as Bluetooth advertisements. Rowing does not require a
connection, so a stick can drop out and come back. The Tab5
listens with the scan it already runs for the heart rate sensor and the Shelly
button. This is a first version: expect to tune it on the water.

**What you see on the Crew screen** (between Stroke and Plot, only with at least
one stick paired):

- **Stern up** is the rower's view, with green starboard on the left and red
  port on the right. Tap it for **Bow up** when steering. The Tab5 remembers
  your view without changing the rig, sensor assignments or map orientation.
  During a session the port badge shows the current split per 500 m and the
  starboard badge shows stroke rate in spm, large enough to read from a distance.
- The hull shows seat numbers, starting at the bow. A dim number means no
  sensor is active at that seat. **No signal** means a paired stick is
  offline. A battery icon warns of low charge.
- Each oar pivots through its measured sweep angle. The view scales the rig
  to fit the boat, not the angles to fit individual rows. Oars stay the same
  length and may cross. Tap a seat number to select it when oars overlap.
- Watch each blade turn independently: a thin edge means **square**, a broad
  face means **feathered**. An outline means the stick hasn't reported a blade
  angle yet. It needs to see both positions during a stroke to learn square.
  Blade width changes evenly with the reported turn so you can see when
  squaring starts.
- With multiple paired seats, look across each seat's row for **CATCH** and
  **FINISH**. Aim for a vertical line of dots at the centre marks. Left means
  early, right means late. Rings mark the reference seat on both tracks.
  Dots show the average over the last five strokes: green within 25 ms,
  orange within 50 ms, red beyond. A blank track means no comparison yet.
- Tap a paired seat or its oar for diagnostics. **BOAT** changes the boat,
  **SEATS** opens seat setup, and **SENSORS** opens every seat's sensor list.

**LINE UP ARCS** is on by default. After three full strokes OpenRowCoach aligns the
live arcs on Crew and the large OARS tile, using each stick's last five good
strokes. Turn it off to see the angles straight from the sticks. Alignment
changes neither the recorded angles nor the arc lengths or timing.

Under **SEATS**, open the seat and tap **AUTO** beside the oar to start learning
its centre again. For a manual zero, tap **ZERO**, put the oar perpendicular to the boat and
tap the red **CONFIRM** within four seconds. OpenRowCoach takes the angle at the
second tap. Nothing is sent to the stick. A new stick
zero, a sudden half-turn correction or a restart clears the manual display
zero. Both controls turn alignment on and work on OpenRowCoach only; the sticks
broadcast but do not receive commands.

The reference is the highest numbered seat that is online and has strokes, the
stroke seat in a crew boat (seat 1 is the bow). A paired seat counts once.
OpenRowCoach matches catches less than 600 ms apart on the same clock and averages
the two catches, finishes and stroke metrics. If a partner hasn't reported
after 900 ms, the available oar counts alone and **1 oar** marks that stroke.
A late partner cannot add a second crew stroke. The seat remains eligible as
the reference as long as at least one stick is online and reporting strokes.

**What "catch" and "finish" mean here.** They are the turning points of the oar
at the two ends of its arc, not the blade entering and leaving the water. Every
stick measures them the same way, so seats compare fairly with each other, but
the numbers will not match what you see at the blade. The catch is the turn that
is followed by the drive. The stick knows the drive as the shorter phase, and as
the one in which the blade does not turn: it feathers and squares up inside the
recovery.

**What a stick remembers.** Which way the drive turns and which end of the shaft
is the blade do not change while the stick stays on the oar. A stick learns both
from real strokes only (at least 45° wide, with the blade feathering at least
45°), so handling the oar in a pause does not confuse it. Once known they hold
for the rest of the outing, also in a slow start after a pause. A stick that is
turned round on the shaft needs about five strokes to notice.

**The blade.** The stick also follows the oar turning about its own shaft and the
tilt of the shaft. Square is learnt from the middle of every drive and feathered
from the middle of the recovery, so the mounting does not matter. Per stroke it
sends how far the blade feathered, when it was half way flat after the finish and
half way square again before the catch, and the tilt of the shaft (positive with
the blade end up) in the middle of the drive and of the recovery. The difference
between those two tilts, how far the blade travels up and down, is the reliable
number. The level itself is only as good as the stick's sense of "up", which the
swing and the boat's surge still pull by a few degrees. Sticks with older firmware
keep working; their rows simply have no blade figures.

**Mounting.** Fasten the stick to the oar shaft, any position and direction,
with the screen where the rower can read it. Fix it so it cannot rotate on the
shaft. The same stick must stay on the same oar.

**Zeroing.** A stick zeroes itself after about 15 to 20 strokes. The oar turns
about a pin that is fixed to the boat, so across the boat the stick only feels
gravity and the oar's own swing about that pin; the boat's surge runs along it.
The stick keeps a running fit (about the last 40 s) of the one level direction
for which that holds, and with it where on the oar it sits. Once that direction
comes out the same (within 2°) four strokes running, it becomes 0 degrees, and
from then on it follows slowly. If the automatic zero is half a turn out, four
consistent full strokes can correct it. The stick shows `auto zero`; **SEATS**
shows the stick and OpenRowCoach modes separately. In simulation it lands within about 6° of
square, with full boat surge; less surge (a slow paddle) makes it less sure.
For an exact zero, hold the front button (A) for two seconds with the oar
square to the boat (blade at right angles): the screen flashes and that
position becomes 0 degrees, and a zero by hand is kept over the auto zero.
Until a stick is zeroed either way the angle is relative to where it started,
and the stick shows `not zeroed`. Knowing where it sits on the oar also lets the
stick take the oar's swing out of its accelerometer, which keeps its sense of
"up" from drifting over a long session. The B button switches between the angle and
a large version of its id. The stick works out which way is the bow: the catch
always has the larger angle.

**Pairing.** Settings → SENSORS → **Oar sensors** → **OPEN**, then open a seat.

1. Keep **SINGLE / SWEEP** for the original setup or select **SCULLING**.
   Existing assignments stay single until you choose which side the stick is on.
   No StickS3 update or re-pairing is needed.
2. Tap **PAIR** beside the intended oar, press that stick's front button and
   check its four-character ID (e.g. `4BE3`). Repeat for the other oar if fitted.
3. **FORGET** frees just that stick. To move one, forget it before pairing it
   elsewhere. To return to sweep, leave at most one stick on the seat.
   Assignments survive a restart.

**Log.** While a session records, every stroke of every stick adds a row to
`S####_oars.csv`:

| Column | Meaning |
| --- | --- |
| `t_s` | session clock when the row was written |
| `seat`, `stick` | seat number (1 = bow) and the stick's id |
| `side`, `paired` | `single`, `port` or `starboard`; `1` if both sensors were configured for this seat, even when one was offline, otherwise `0` |
| `catch_t_s`, `finish_t_s` | when this stick's catch and finish were, on the same clock as the other files |
| `catch_offset_ms`, `finish_offset_ms` | against the reference seat, positive = later (empty when no reference stroke matched) |
| `catch_deg`, `finish_deg`, `arc_deg` | oar angle at the catch and finish, and the difference |
| `drive_s`, `recovery_s` | phase times of this stroke on this oar |
| `rssi`, `battery_pct` | signal and the stick's battery |
| `feather_deg` | how far the blade turned from square in the recovery before this catch |
| `feather_ms`, `square_ms` | blade half way flat this long after the previous finish, and half way square again this long before this catch (negative: after it) |
| `drive_tilt_deg`, `recovery_tilt_deg` | the shaft's tilt in the middle of this drive and of the recovery before it, positive with the blade end up |

The blade columns are empty for sticks with older firmware, and when the stick could not tell (no feathering, or
not enough strokes yet to know which end is the blade).

Every packet of every stick, about 20 a second, also adds a row to `S####_oarlive.csv`: `t_s` on the session
clock, `seat`, the oar's `angle_deg`, `feather_deg` (0 square, about 90 flat) and `tilt_deg` at that moment,
then `stick`, `side` and `paired` as above.
That is the whole swing of the oar, not only its turning points.

**Battery.** The StickS3 has a 250 mAh cell. To make it last, the stick runs its CPU at 80 MHz and its screen
sleeps: it is on for a minute after the start and for 30 s after every button press (A or B wakes it; the
press that wakes it does nothing else). OpenRowCoach shows a stick's battery in the seat list, and on the Crew
screen once it is at 25% or below. The percentage is the median voltage of the last 10 s on a Li-ion discharge
curve, which tops out at 4.15 V: that is where a fully charged cell of this size actually rests, so a full stick
reads 100%. On USB the level is the voltage minus the lift of the charging current, and that lift is tapered away
towards full (the charger cuts the current as the cell fills), so a stick that has finished charging reads 100%
rather than looking like it still has to charge further. It only goes down
while the stick is on battery and shows a `+` while USB is plugged in, then it is an
estimate, because the charger lifts the voltage. The stick also switches off the 5 V boost converter that
M5Unified turns on by default (Grove, Hat and IR power, none of which is used): left on, it drained the cell
and fought the USB supply, so the stick barely charged and its voltage reading jumped by 100 mV. A cell that
is nearly empty reads a few percent below 3.5 V.

**Charge mode.** The stick's charger has a fixed current that the firmware cannot change, and what the stick does
meanwhile (20 radio packets a second, the IMU at 100 Hz) comes out of it. So a stick that sits still on USB for a
minute stops advertising and sleeps its screen; moving it, a button press or unplugging USB wakes it. It then
does not show on the Crew screen while it charges. Measured on one stick, between 3.8 and 4.0 V, the voltage rose
about 10% faster in charge mode at best, which is within the noise of the test: the charger itself sets the
charge time, a stick takes roughly an hour and a half from 3.7 to 4.0 V.

**Build.** The page you get with the big side button (the big ID) has the git commit and build time of the
firmware at the bottom, for example `6dc772d 30 Nov 18:32`; a `+` after the commit means it was built with
uncommitted changes. It is also in the stick's boot line on USB serial.

For a discharge test the stick logs its battery voltage and level every minute in flash (the last 16 hours,
screen, USB and charge-mode state included, `c` for charge mode). Plug it in over USB and send `h` on the serial
port (115200 baud) to print it, `x` to clear it, `s` to switch its screen, `c` to switch charge mode and `n` to
turn the automatic charge mode off or on (for comparing charging speed, until the next start).

#### Manage sticks from the Tab5

1. **First install or recovery:** use the [install page](https://fusiscaesar.github.io/Open-Row-Coach/)
   in Chrome or Edge, press **Oar sensor (StickS3)**, choose the USB port and
   repeat for each standard stick. Older firmware still supplies rowing data,
   but cannot receive commands. Keep calibration sticks on `sticks3_cal`.
2. Assign the oar as above. In **Settings → Oar sensors**, open the seat and
   tap **Management** on the correct side. Wake the stick if it is charging.
   Select **Link**. Verify the stick ID and compare all six digits. Only if
   they match, approve on the Tab5 and press **A** on the stick. **B** cancels.
   This is separate from assigning a seat. Each stick accepts one controller.
3. **Refresh** reads the current version, rate and capabilities, including
   after a Tab5 restart. Choose **20, 30 or 40 Hz** to save a broadcast target;
   sampling stays at 100 Hz. A short connection interrupts that stick's
   broadcasts, so change settings at the dock. **Power off** requires a
   second tap and is blocked while recording. Wake a powered-off stick by hand.
4. On `sticks3_cal`, **Start** and **Stop & save** operate the local raw
   recorder. A saved recording is never overwritten. Fetch it by USB. This
   build uses the other firmware slot for samples, so updates are USB-only.
   Never flash the standard layout over a calibration log you still need.

To replace the Tab5, use the stick's menu (double-click A, single-click to
advance, double-click to select and again to confirm unlink). **Unlink locally**
on the Tab5 clears its copy only. Moving seats does not unlink a stick.
Authorization keys are not included in SD backups. If linking was interrupted
after approval, unlink on both devices before starting again.

**Offline firmware update.** With a mounted SD card, open **Management →
Firmware → Download** on Wi-Fi. The Tab5 keeps a verified copy across restarts.
At the dock, stop recording, wake the sticks and make sure both devices have
at least 25% charge. Refresh each linked stick if needed, select the eligible
sticks, review the version and confirm installation. The Tab5 updates one
stick at a time. Keep both powered on until it reconnects and verifies the
new version. No Wi-Fi credentials are sent to the sticks.

If an update is interrupted, refresh the version before retrying. Cancellation
cannot undo a completed activation. The standard stick writes only the
inactive slot and checks the image before switching. It tests its IMU and
Bluetooth on first boot; a failed trial should revert to the previous slot.
Use the USB installer if a stick no longer starts or advertises.

**Building the stick firmware.** The stick is its own PlatformIO project in
`stick/`; `src/oar_protocol.h` is shared with OpenRowCoach firmware:

```
cd stick
python -m platformio run -e sticks3 -t upload
```

There is no StickS3 board file yet, so the project builds as an ESP32-S3 dev
board with the M5Unified library, and the stick runs `NimBLE-Arduino`.

**Optional blade-height calibration.** See the [Dutch crew checklist and USB instructions](stick/kalibratie-nl.md).
Choose **Oar sensor (StickS3 Calibration)** in the [USB installer](https://fusiscaesar.github.io/Open-Row-Coach/#calibration).
Back up recordings before switching. Leave **Erase device** unchecked to keep
your Tab5 link. If the stick shows `CAL PREP` after a previous wireless update,
prepare the recording space using the USB instructions or repeat the install
with **Erase device** checked. Erasing deletes recordings, settings and pairing.
The standalone `sticks3_cal.factory.bin` from [GitHub Releases](https://github.com/FusisCaesar/Open-Row-Coach/releases)
also clears pairing and settings when flashed at `0x0`. The Tab5 cannot install
or update this variant.

The separate `sticks3_cal` build uses the second app slot and SPIFFS space for one local
recording (192,000 samples, 32 minutes at 100 Hz). Hold B for two seconds before
the static checks; verify `REC` on both sticks. An unplugged calibration stick
with empty storage also starts after two qualifying rowing strokes. Hold B again
to save (`CAL SAVED`). No automatic erasing. Standard `sticks3` is unchanged.

**Oar details / stage 1** (Tab5 + `sticks3_cal`): tap a seat row in Crew, or
open Settings → Oar sensors → seat → DETAILS / TEST. Compare tracker readings
with a signed sensor axis (`As`), chosen so blade-up increases tilt while
feathering alone leaves tilt unchanged. Set the rig dimensions under `Afstelling`.
Use the normal START button to record, select one or both oars, then `Test starten`.
The Dutch wizard saves diagnostic packets and snapshots to `S####_oardiag.csv`
on the SD card alongside the normal streams. Use `python tools/fetch.py COM10 latest`
after STOP. Diagnostics stay local; no cloud upload or automatic calibration.
Calibration sticks interleave one diagnostic advertisement per three ordinary
v2 pages (~5 and ~15 Hz respectively at the default rate, before packet loss).
The test wizard does not start the stick's separate high-rate recorder;
use **Management** on a linked calibration stick for that.

From the repository root, `python tools/stick_cal.py COM11` exports the stick's timestamped
accelerometer (1/2048 g), gyro (1/16 °/s), tracker angles and stroke count to CSV.
The stick clock is independent of the Tab5. Keep the matching Tab5 session including `_oarlive.csv`.
Downloads never erase data. Back up the CSV before explicitly clearing or reflashing the stick.

**Trying it without sticks.** The `tab5_sim` build creates a paired quad.
Starboard catches about 40 ms after port, and seat 1 loses its starboard signal
for the last 12 seconds of each minute. `tools/oar_sim.py` is a Python copy of the stick's tracker
with a rowing simulation (`--selftest` checks catch and finish timing, bow and
stroke side, seat offsets, and the blade: feather angle, when it feathers and
squares, and the shaft's tilt; that pauses with the oar being handled, slow starts
and a stick that is turned round do not swap the catch and the finish or the two
ends of the oar; every case also rows once without a zero by hand
and checks that the auto zero lands within 10° by stroke 30; `--plot` draws it).
The simulated stick sits off the pin on the oar and the boat surges and sways. Change the tracker in
`stick/src/oar_tracker.h` and the Python copy together.

**Known limits.** The angle drifts a little with the gyro and is pulled back
towards the middle of the arc every stroke, so very short or very irregular
strokes read less well. A stick that was knocked loose follows its new place
through the auto zero, unless it was zeroed by hand; then zero again. The auto
zero has only been tried in simulation so far, not yet on the water. How many packets reach OpenRowCoach while the
heart rate sensor and the Shelly button are also in range has not been measured
on the water yet.

### Settings

Six tabs. Values are kept in flash.

**STROKE**

- Catch threshold factor (× RMS), default 1.8. Lower if strokes are missed.
- Catch threshold floor (g), default 0.12. A minimum even when the boat is quiet.
- Threshold from last 5 catch depths: follow your recent catch size instead of
  a fixed multiple of RMS. Helps in rough water (fewer double counts).
- Rec:drive target shift. Added to the rate-based target (2.5 at 20 spm).

**DISPLAY**

- Theme: light (paper map) or dark (dark UI and dark map). Brightness shares its row.
- Rotate screen 180, for a case mounted the other way up (camera image follows). Camera mirror image (on by default)
  shares its row.
- Language: **CHANGE** switches between English and Dutch, the same as **EN** / **NL** on the Efficiency and Stroke
  screens.
- Shelly BLU button: **PAIR** / **FORGET**, see above.

**SENSORS**

- Heart rate sensor: **PAIR** / **FORGET**, see above.
- GPS+IMU fusion for distance/stroke: complementary filter (high-passed IMU
  speed + low-passed GPS). When on, the dist/stroke tile shows `m*` instead of
  `m`.
- Raw IMU logging at 100 Hz, on by default. About 13 MB per hour; needed for
  session analysis and detector replay.
- GPS: **OPEN** shows the same tiles as the GPS page. The row shows
  `SEARCHING`, `FIX`, `SCANNING` or `NO LINK`.
- Oar sensors (StickS3, experimental): **OPEN** shows the seat list, see
  [Oar sensors](#oar-sensors-experimental).

**WIFI**

The saved network, or **No network saved**. **FORGET** drops it. Below that,
the access points in range (2.4 GHz), strongest first, with signal level and
`open` or `lock`. Tap a locked network and type the password on the on-screen
keyboard (**SYM** for symbols). Tap the saved network to join it again without
retyping. **RESCAN** looks again. The Wi-Fi icon in the top bar turns black once
it is connected.
Wi-Fi still turns off when you leave Settings, except while the Maps screen is
open.

**ACCOUNT**

Enter your email, tap **SEND CODE**, then enter the six-digit code and tap
**SIGN IN**. Once signed in, **EDIT NAME** changes the welcome name without
changing your online profile. **SIGN OUT** clears the stored greeting.

**SYSTEM**

**RESTART** and **POWER OFF** sit on the top row. Tap one and it turns red and reads
**CONFIRM** for four seconds; tap it again to go ahead. A running session is stopped
and its files are closed on the card first, so the recording so far is kept. Power off
sends the board's power-off pulse. If USB-C power is plugged in, the board may keep its
supply; it then goes to deep sleep with the screen dark and wakes on a reset.

Below that, one line each for:

- **CPU load**: how busy each of the two cores was over the last second, and the clock.
  Core 0 runs the IMU, GPS and logger tasks; the screen and the main loop run on core 1.
- **Internal RAM**: free now, the largest block that can still be allocated (a low value
  next to plenty of free memory means the heap is fragmented), and the lowest free amount
  since the tablet started. Bluetooth and every task live here.
- **PSRAM**: free of total. Screen buffers, maps and tracks.
- **SD card** present or not, how many log lines were dropped, and the build: the
  git short commit and the date and time of the build (for example `d538277 6 Apr
  09:12`), `SIM` on a simulation build, and the time since the tablet started. A
  `+` after the commit means it was built with local changes that were not
  committed.

![Settings screen](shots/settings.png)

### Sessions screen

Lists every session on the card with its number, start date and time, duration
and size. A race finished on a segment is named after it, for example
`Tromp - S2 race`. The header reminds you of `python tools\fetch.py COM10` to copy them
off.

- The pencil gives a session a name such as `Bosbaan intervals` (on-screen
  keyboard). Its files become `S0022_Bosbaan_intervals_imu.csv` and so on, and
  `fetch.py` and the analysis app understand both forms. A training's results
  file is renamed with them, so it stays in the History tab under the new name.
- Tap a session's name to review it: the GPS track on the offline map, coloured
  from red (slow) to green (fast) with a start dot and a finish square, plus
  distance, time, average split, fastest 500 m, average rate, strokes, distance
  per stroke, top speed, average and maximum heart rate, and graphs of split,
  rate and heart rate over the session. Drag the map to pan, +/− to zoom, tap
  the map to fit the whole track again; **BACK** returns to the list. The track
  is drawn without a map when no map on the card covers it.
- A session without a GPS fix still shows what was recorded: time, average
  rate, strokes, laps, average and maximum heart rate, and the rate and heart
  rate graphs.
- The trash can, tapped twice (it turns red after the first tap), removes all
  files of a session, including a training's results; its entry then leaves
  the History tab.
- **UPLOAD** checks the analysis app and opens a picker. Tap **ALL** or the
  sessions you want, then **UPLOAD**. Only missing sessions with an IMU file
  are offered. A name conflict is skipped so an existing upload is not
  overwritten. **STOP AFTER THIS** finishes the current upload and leaves the
  rest.
- **CLEANUP** can delete short sessions under 30 seconds, including any you
  have not uploaded, or every session already stored in the analysis app.
  Confirm with **DELETE FROM SD CARD**. Copies in the analysis app stay.
- **RELOAD** rescans the card and checks uploads and Strava again.

![Sessions screen](shots/sessions.png)
![Session review](shots/session_review.png)

### Training

A hands-free interval mode: build a program once, tap **ARM**, put the tablet
down and row. The tablet counts you in, switches between efforts, counts down
recoveries and stops the recording by itself. No taps during the piece.

**Flow**

1. **Open it.** On Home, tap **TRAINING** while no session is running, or swipe
   down and tap **Training**. It is in the overview in both modes and is not
   part of the arrow cycle.
2. **Pick or build.** The screen has four tabs. **Programs** lists
   **My programs** and **Example programs**; tap one to preview it. The copy
   icon saves an example to your own list, and **EDIT** opens one of yours or
   edits a copy of an example. **Exercises** lists your exercises and the
   examples; tap one to start it on its own. **History** lists finished
   trainings (see below). **New** has a card each for a new program and a new
   exercise.
3. **Preview and lead-in.** The preview lists every step, repeat and recovery
   with the number of efforts. Choose **3, 5 or 10** lead-in strokes, then tap
   **ARM**. This starts one recording; rowing is not needed yet.
4. **Lead-in.** The first target is shown with a large countdown that follows
   your catches. With 5 selected it shows **5** while waiting, then **4, 3, 2, 1**
   and **GO NEXT** on successive catches. The catch after that starts the work
   and counts as stroke one. Lead-in strokes never count towards a result.
5. **Work.** The biggest number is what is left: metres, strokes or time. You
   also see the exercise and repeat, the live value against its target range
   with a plain cue (for example a `2:08` split against `2:00-2:05` says
   **SPEED UP**), the optional second target and a preview of the next step.
6. **Recovery.** A countdown, the previous effort's results and the next
   target. With zero recovery the next effort starts at once and the previous
   result is shown briefly.
7. **Finish.** After the last effort the recording stops by itself. The result
   screen shows totals and a scrollable result for every effort and repeat:
   target, actual average and percentage in range, for example
   `24-26 spm  25.1 avg  85% in range`. An effort you stopped early is marked
   **INCOMPLETE** or **NOT RUN**; a signal that was missing is marked too.
   The results are saved to the SD card with the recording.
8. **Stop early.** Tap **STOP**, then **CONFIRM**. The recording is stopped and
   kept, with what was done scored.

**Exercises and programs.** An exercise has one length (metres, strokes or
`mm:ss`), a primary target range (split per 500 m, stroke rate, metres per
stroke or heart rate) and an optional second target. The exercise editor has
the tabs **Length**, **Goal** and **Secondary goal**; a step inside a program
adds a **Repeats** tab for repeats and recovery. A program is a list of
steps with a repeat count for each and a recovery **between repeats** and a
recovery **before the next step**. One level of repeated **groups** is
supported. No rest is added after the last effort. Steps can be added, edited,
moved, copied and deleted. A saved program keeps its own copy of each
exercise, so editing the library never changes a saved training.

Example, **Mixed example** in the list: **5 lead-in strokes, 3 x 500 m with
90 s between, 2 min recovery, then 4 x (20 strokes hard + 10 strokes easy)**.
The easy strokes are an exercise that is measured, not rest, so this program
has **11 scored efforts**.

**Sensors.** Work statistics are kept apart from the session totals. Average
split is the time over the distance, not an average of displayed splits.
Readings that cross a change of phase, or a stretch with no signal, are not
scored. If GPS is lost, the screen says so, metres stop counting and the jump
when it returns is dropped; strokes and time efforts carry on. A missing heart
rate sensor is shown as no data.

**History.** The **History** tab lists every finished training, newest first,
with its name, date, distance, time and how many efforts were completed
(**COMPLETE** or **STOPPED EARLY**). Tap one to open the same result screen
as after the piece, with every effort and repeat. The trash can, tapped twice,
deletes the results only; the recording stays. A training that could not be
read says so instead of opening.

**Recording.** Lead-in, every effort and every recovery is a lap of its own in
`_laps.csv`. `_info.csv` has `kind,training`, the program and, for each lap,
a `training_lap_<n>` line (phase, effort, repeat and group) and, for work, a
`training_goal_<n>` line with its target ranges. The results of every effort are
also written to a `_training.csv` file of the same recording, for example
`S0023_Mixed_example_training.csv`, and the recording is named after the
program. Existing file formats are unchanged. During a training a second recording, manual laps and a race start are blocked.
Without an SD card it still runs on screen.

**Saving and backup.** Programs and exercises are stored on the tablet with a
version number and size limit. A save that fails leaves the old data as it
was, and the list says when it is full. They are included in the SD card
backup `/rowing/nvs_backup.bin` with the other settings, so they come back
after a reflash.

## Session logs

Each session writes `/rowing/S####_*.csv` on the SD card:

| File | One row per | Contents |
| --- | --- | --- |
| `_strokes.csv` | stroke | rate, drive/recovery time, one-stroke split (`split_s`), the 3-stroke split shown on screen (`split3_s`), speed, distance per stroke, distance, catch depth, check, bounce, position, catch time (`t_s`), and `rescued` when the normal threshold missed it |
| `_seconds.csv` | second | UTC, position, speed, the 3-stroke split, distance, rate, HDOP, satellites, battery, heart rate (empty without a sensor), free internal heap (`heap_free_b`), largest free internal block (`heap_largest_b`), heart rate state (`hr_state`) and the number of oar sensors heard (`oars_online`) |
| `_laps.csv` | lap | lap time, distance, average split and rate, strokes, average and maximum heart rate |
| `_oars.csv` | stroke of an oar sensor | catch and finish time, offset against the stroke seat, raw oar angles, drive and recovery, blade feathering and tilt, and the stick's zero flags (`stick_zeroed`, `stick_auto_zero`) at reception (only with oar sensors paired, see [Oar sensors](#oar-sensors-experimental)) |
| `_oarlive.csv` | packet of an oar sensor (about 20 a second per stick) | the oar's angle, feather and tilt at that moment |
| `_training.csv` | effort of a Training | the program's results: totals and, for every effort and repeat, its length, time, distance, strokes, goals with average and percentage in range, and signal gaps (only for a [Training](#training); it stays on the card and is not uploaded) |
| `_info.csv` | setting | build, start time, and the detector settings in use, so a session can be replayed exactly |
| `_imu.csv` | IMU sample (100 Hz) | raw accelerometer and gyro, filtered and unfiltered surge, vertical, threshold, catch / finish flags, GPS speed, and the boat's motion: sway_lin_g (sideways acceleration), 
oll_deg and yaw_deg (only with raw logging on) |

`t_s` is the same clock in every file, so strokes and IMU samples line up.
`_info.csv` records where the session time came from (`time_source`: NTP, GPS
or RTC).

## Exporting to Strava or Garmin Connect

### Send selected sessions to Strava

Sign in with the same account on OpenRowCoach and in the [analysis app](https://openrowcoach.com/).
Connect once in the app under **Account → Strava**, or on the device under
**Settings → Account → Strava → Open**. For device setup, scan the one-time QR
code, approve on your phone, then tap **Check status** and confirm the athlete.
Connecting does not send any recordings.

- On OpenRowCoach, open **Sessions**, tap **Strava** on the row you want,
  check the athlete and confirm **Send to Strava**. A recording found only on
  the SD card is first saved privately to the analysis app over Wi-Fi. The
  ordinary upload button sends a recording only to the analysis app.
- In the analysis app, use **Overview → Export session** for one recording or
  **Account → Strava sessions** to select up to 100 of your own recordings.
  Successful uploads link to the activity. Both interfaces use the same upload
  history. If a result is uncertain, check Strava before uploading a file yourself.

### Optional automatic uploads

Enable auto-upload separately on each device under **Settings → Account → Strava**.
Only new sessions recorded with it on are queued. No older recordings are sent.
Leave **Raw IMU logging** enabled and wait for a valid clock and GPS track. After
stopping, leave the card in place; OpenRowCoach remembers up to 24 pending rows
and sends them when idle on Wi-Fi. **Pause** affects automatic uploads on that
device. **Disconnect** revokes the shared connection for the whole account.

Strava receives a Rowing activity with the route, distance, speed, stroke rate,
laps and available heart rate. Its description includes available rowing metrics
such as split, stroke count and metres per stroke. Strava's own activity privacy
settings determine who can see the activity. Raw IMU data stays off Strava.

### File export

Use **Overview** in the [analysis app](https://openrowcoach.com/) to download
GPX or TCX. To export offline, use `python tools/fetch.py COM10 latest` here,
then follow the [command-line export instructions](https://github.com/FusisCaesar/Open-Row-Coach-Analysis#manual-file-uploads)
in the Analysis repository. Pass `--dir` with the path to the downloaded files.

## Recording strokes for detector tuning

1. Check **Raw IMU logging** is ON in Settings (it is by default) and press **START**.
2. The **Plot** screen says `REC S####` while it records.
3. Row a mix: steady state, rate changes, starts, easy paddling, rough water,
   stopping and restarting. Row at least a few minutes so the detector has
   settled, and keep OpenRowCoach firmly mounted: tilting it mixes gravity into the
   signal.
4. Tap **STOP** then **CONFIRM** when done. Name the session on the **Sessions** screen if you
   like. Then copy the files with a card reader (`/rowing/` on the card), or over
   USB:

   ```powershell
   python tools\fetch.py COM10                 # list the sessions on the card
   python tools\fetch.py COM10 latest          # download the newest into recordings\
   python tools\fetch.py COM10 7 9             # or specific sessions; 'all' for everything
   ```

   About 550 KB/s, so an hour of rowing downloads in under half a minute. Files
   already in `recordings\` are skipped. Stop the session first: downloads are
   refused while it is recording.
5. For plots and offline detector replay, open the downloaded files with
   [the analysis tools](https://github.com/FusisCaesar/Open-Row-Coach-Analysis#offline-analysis).

## Serial tools

Open the port with DTR/RTS held low; otherwise opening it resets the ESP32-P4.
The scripts in `tools/` do this.

| Command | What it does |
| --- | --- |
| `N` | next screen |
| `M` | open Maps (refused while recording) |
| `C` | cycle PIP off / camera / map (Home) |
| `V` | picture-in-picture ↔ full width |
| `H` | cycle map head-up / bow-up / north-up |
| `+` / `-` | zoom the map |
| `G` / `X` / `L` / `R` | start / stop / lap / reset |
| `g` | open GPS diagnostics (`N` or BACK returns) |
| `t` | open the target list (`N` or BACK returns) |
| `s` | open the segment list (`N` or BACK returns) |
| `h` | pair the strongest heart rate sensor in range |
| `S` | screenshot (RGB565; use `screenshot.py`) |
| `D` | list `/rowing` session files and `/map` files |
| `B path` | download a file (`fetch.py`) |
| `U path size crc` | upload a file (`send_file.py`) |
| `W SSID\|PASSWORD` | join Wi-Fi and remember it; `W ` reconnects |
| `T x y` / `P x y` / `Z x0 y0 x1 y1` | tap / hold / drag |
| `F` then `Y` within 10 s | erase the SD card (one FAT32 partition) and restart |
| `K` | for 10 s, print every change on the inputs of the two PI4IOE5V6408 expanders (Power button diagnostic) |

```powershell
python tools\serial_log.py COM10 60                       # print status every 5 s and every stroke
python tools\serial_log.py COM10 120 --send "1:J"        # OTA download and checksum only; no flash write
python tools\serial_log.py COM10 60 log.txt --send "3:G,40:L,70:X"   # start, lap, stop at those seconds
python tools\send.py COM10 N
python tools\send.py COM10 C
python tools\send.py COM10 H
python tools\send.py COM10 M
python tools\send.py COM10 h
python tools\send.py COM10 'T 640 360'
python tools\send.py COM10 'W MyNetwork|MyPassword'       # single quotes in PowerShell
python tools\serial_log.py COM10 5 --send "1:D"
python tools\serial_log.py COM10 40 --send "1:F,2:Y"      # format the card
python tools\fetch.py COM10 latest
python tools\screenshot.py COM10 shots\main.png           # needs Pillow
```

Status lines on the serial port report IMU rate and overruns, GPS, heart rate,
camera fps, loaded map, track points, heap and PSRAM, uptime and reset reason
(`rst POWERON(1)`, `EXT(2)`, `SW(3)`, `WDT(7)`, `USB(11)` and so on). The boot line and
Settings → SYSTEM (Build row, `start:`) show the same reason.

## Offline maps

Maps are vector `.rmap` files drawn on the device, not raster tiles, so they are
small and fast (a 6 × 6 km city area is about 300 KB). On the water no network is
needed: the map that contains your GPS position is loaded automatically.

### Downloading maps on OpenRowCoach

Tap **MAPS** under the Map screen (between sessions). Wi-Fi switches on while this
screen is open and off again when you leave it. 2.4 GHz only.

- **LIBRARY**: well-known rowing waters. Tap the download arrow; for a map
  already on the card, the circular arrow fetches a fresh copy.

  Netherlands: Bosbaan, Amstel, Tromp (Hilversumsch Kanaal, Hilversum),
  Willem-Alexander Baan, Kralingse Plas, Delftse Schie, Galgewater / Oude Rijn,
  Zegerplas, Reeuwijkse Plassen, Vinkeveense Plassen, Spaarne, Vecht,
  Beatrixkanaal, Paterswoldsemeer, IJssel, Maas.
  Belgium: Watersportbaan (Gent). Germany: Regattabahn Wedau, Beetzsee.
  UK: Dorney Lake, Henley Reach, Tideway. Switzerland: Rotsee. Slovenia: Lake Bled.

  The first time OpenRowCoach finds the Tromp map on the card, it adds **Tromp - BBR**
  and **Tromp - RBB** to **SEGMENTS**. They follow the same five targets in
  opposite directions (about 2,678 m each). Existing courses are kept. You can
  edit, rename or delete either segment; refreshing the map won't reset them.

- **DRAW AREA**: an OpenStreetMap background centred on your position (or on a
  map you already have). Drag to pan, +/− to zoom, tap **SELECT AREA** and drag
  a rectangle over the water you row on (up to 8 × 8 km), then **DOWNLOAD AREA**.
  Boxes already on the card are shown so you can see coverage.
- **ON CARD**: the maps on the SD card with their size. Tap a row to make that
  map the one on screen. It stays there, centred, until you tap locate on the
  map, so a fix on another water does not switch it away while you place
  targets. The one currently shown is marked. A map you drew is named after its
  centre (`Area 52.226 5.072`); tap the pencil to give it a proper name with
  the on-screen keyboard. The file name on the card stays the same. The trash
  can, tapped twice, removes a map.

A download takes 30–60 s, mostly waiting for the Overpass map server; the header
shows progress. OpenRowCoach then converts the data itself (about 2 s) and shows the
new map. Downloads are refused while a session is recording. If the server is
busy, try again a minute later.

![Map library](shots/maps_library.png)
![Drawing an area](shots/maps_draw.png)
![Maps on the card](shots/maps_oncard.png)

**Wi-Fi setup.** On **Settings → WIFI**, pick a network from the list. The same
setup still works from the Maps screen: the first time, tap **WIFI SETUP**
(later: tap **SETUP** beside **WIFI**, then **CONFIRM**). OpenRowCoach opens its own
network `OpenRowCoach` and shows a QR code; scan it with your phone, or join
that network and open http://192.168.4.1, then pick your home network (2.4 GHz)
and enter its password. OpenRowCoach remembers it. Tap **CANCEL SETUP** to leave
without changing it. Over USB you can also send
`python tools\send.py COM10 'W MyNetwork|MyPassword'` (single quotes in PowerShell).

![Wi-Fi setup](shots/maps_setup.png)

Map data is fetched over plain HTTP from overpass-api.de (that server only
accepts TLS 1.3, which the ESP32 TLS stack in this core does not support); the
background map uses HTTPS from tile.openstreetmap.org without certificate
checks. Only public map data is transferred.

### Building maps on a PC

Alternatively build a map with `make_map.py`
(needs `requests`, `osm2geojson`, `shapely` and `pillow`), then upload it to the card.

```powershell
pip install requests osm2geojson shapely pillow
python tools\make_map.py --center 52.3245,4.8360 --radius-km 3 --name "Bosbaan" --out maps\bosbaan.rmap
python tools\send_file.py COM10 maps\bosbaan.rmap /map/bosbaan.rmap
```

`make_map.py` queries the Overpass API for water, bridges, locks, weirs, piers
and rowing clubs, clips and simplifies them, and writes the `.rmap` plus a
`.png` preview so you can check it before uploading. `--bbox south,west,north,east`
is an alternative to `--center` / `--radius-km`. `send_file.py` streams the
file to `/map/` on the SD card in small acked chunks and verifies a CRC; the
firmware picks up the new map without a reboot. Uploads are refused while a
session is recording. Map data is
(c) OpenStreetMap contributors, [ODbL](https://www.openstreetmap.org/copyright).

If `overpass-api.de` is unreachable, pass another Overpass server with `--overpass-url`
(or set `OVERPASS_URL`), for example `https://maps.mail.ru/osm/tools/overpass/api/interpreter`.
`--meta maps\tromp.rmap.json` writes a sidecar with the extent, size and OpenStreetMap
attribution for anything that bundles the map without the Map screen.

`maps/tromp.rmap` covers the same area as the Tromp library entry (52.2157 to 52.2533 N,
5.0324 to 5.1465 E, about 290 KB). It is the map for the web demo, which bundles it
as `/map/tromp.rmap` together with `maps/tromp.rmap.json`. The Map screen draws
"(c) OpenStreetMap" in its bottom-right corner next to the zoom buttons.
`tests/host_render/build_map.sh maps/tromp.rmap track.csv out.png` draws that screen on a
PC from a map and a `elapsed_s,utc,lat,lon` track CSV.

## On-water validation against an NK SpeedCoach

1. Mount OpenRowCoach next to the SpeedCoach. Check **Raw IMU logging** is ON in Settings.
2. Start both at roughly the same time. Row a mix: steady state at 18–22 spm,
   a few minutes at 24–28, some starts and bursts at 30+, and some easy paddling.
3. Export the session from NK LiNK Logbook as CSV and copy the SD card files.
4. Run the [SpeedCoach comparison and replay tools](https://github.com/FusisCaesar/Open-Row-Coach-Analysis#on-water-validation-against-an-nk-speedcoach)
   in the Analysis repository. Compare rate, split and distance per stroke before
   changing the detector settings.

Tuning hints:

- **Missed or doubled strokes**: the automatic threshold (on by default) reads
  how deep your catches are over the last half minute, so a 4, a 2 or a steer
  seat far from the stroke all work without changing anything. A change in the
  Settings screen applies at once, mid-session. It needs about ten seconds of
  rowing before it knows the depth; until then it sits at 0.045 g.
- With the automatic threshold off, K and the floor are fixed: lower both (0.08 g,
  K about 1.2) for smooth or shallow catches, raise K for rough water or a big
  bounce at the finish. K × RMS is what normally sets the bar, so lowering only
  the floor does nothing until it is below that.
- Drive and recovery look swapped on the Plot screen during the first strokes
  without GPS: the forward direction is still being learned from the stroke shape.
  It settles within a few strokes, and GPS overrides it from about 10 s of rowing
  with a fix.

## How it works

- **Stroke rate**: gravity is tracked with a slow average and removed. The
  remaining acceleration is band-passed (0.1–3 Hz) and projected onto the
  horizontal axis with the most motion. The catch is the sharp deceleration dip:
  a catch is the midpoint of where the signal crosses an adaptive threshold
  on the way down and up again. The threshold is 0.55 × the typical catch depth,
  never below 0.045 g: the deepest surge is kept per second, the deepest of the
  last four seconds always holds a catch, and the typical depth is the median of
  those over the last 30 s. A dip only counts when the surge then climbs at least
  0.06 g (or half the threshold) above zero within 0.8 s: that is the drive. A
  slow stroke has a second, shallower dip halfway through the recovery with no
  drive after it, which is how a 2-man boat at 18 spm used to be counted at
  twice the rate. (With the automatic threshold off, the threshold is K × RMS or
  0.6 × recent catch depth, and a dip counts at once.) When that misses, a shallower dip still counts if it lands where the last intervals say
  the next stroke should be: the catch itself between 90% and 135% of that
  interval, at half the threshold but never below 0.06 g. The dip is allowed to
  start a little earlier, so the crossing is not cut off. That stroke becomes
  the new anchor, so a run of light strokes stays tracked, and its depth is
  remembered. The chain stops after
  120 such strokes in a row; a normal catch or a pause starts it again. Rate is
  the average of the last 3 stroke intervals. Strokes more than 6 s apart are a
  pause, not a slow stroke.
- **Forward direction**: the catch dip is short and deep, the drive is long and
  shallow, so the forward acceleration has negative skew. When GPS is moving, the
  integrated acceleration is correlated with the GPS speed fluctuations, which
  settles the direction even for smooth rowers. The receiver reports speed late,
  so the acceleration is held back by that much first. Compared without the
  delay the two are a fifth of a stroke apart and the match can tip either way.
- **GPS delay, measured**: how late the speed is differs from one outing to the
  next (0.1 to 0.6 s over the recordings so far; the time stamp is when the
  sentence is read, so it includes the receiver and the serial line). The
  integrated forward surge rises and falls with the speed of the boat once per
  stroke, so the two curves match best when the surge is held back by exactly
  that delay (`gps_lag.h`). The match is kept as a running average of about a
  minute at 19 delays between 0 and 0.9 s, once forward is known from GPS and
  the boat moves faster than 1 m/s, and the delay with the best match is taken
  about once a second (a quarter of the way each time, so it settles gently).
  Both curves go through the same filters, so only the delay is left between
  them; the speed is held between fixes, which adds half a fix interval that is
  taken off again. It starts at 0.35 s (`GPS_LAG_INITIAL_S`) and the first
  reading comes after one to a few minutes of rowing (it waits for forward to be
  known and for 30 s of matching); the estimate is kept when a new session starts. Over the recordings so
  far it follows the delay measured from the whole recording to within 0.04 s on
  average. It is used for the direction check above and to draw the GPS dots in
  a stroke. The info file has `gps_speed_delay_s` (where the session began) and
  `gps_lag_auto`, which the offline replay tool uses to run the same estimate again.
- **Forward held, sway kept apart**: the same comparison is made on all three axes, to learn which way in the unit's frame speeds the boat up. That direction is averaged over a couple of minutes (FORWARD_TAU_S) and, once 30 s of moving GPS agree with it (r of at least 0.3), the surge is measured along it. A sideways push then stays out of the surge, which the axis that follows the largest motion could not promise. What is left, perpendicular to forward and horizontal, is the sway: positive towards starboard, logged as sway_lin_g. The gyro gives the angles: its rate about forward and about up, less its slow average (so bias and a steady turn drop out), integrated with a 3 s leak, logged as 
oll_deg (positive with the starboard side down) and yaw_deg (positive with the bow towards starboard). They are the boat's movement around its own mean, not a compass heading.
- **Split and distance per stroke**: the split on screen is the GPS speed over
  the last 3 strokes, taken as distance over time, so it does not jump with the
  speed swing inside a single stroke. Right after a start or a pause it uses
  however many strokes there are. Distance per stroke stays the GPS speed of
  that one stroke. Distance accumulates GPS positions with a 3 m minimum step so
  it does not drift while stationary. Optionally a complementary filter blends
  GPS speed with the integrated accelerometer for distance per stroke (the `m*`
  tile).
- **Check / bounce**: check is how unevenly the boat decelerates during the
  recovery (scatter around a straight line, in mg); bounce is the vertical
  acceleration RMS.
- **Map drawing**: a full map frame is rendered on the other CPU core so the
  timer and metrics keep updating at 20 Hz while the map refreshes about five
  times a second.
- **Clock**: logs are UTC; the screen shows local time. NTP when Wi-Fi is up,
  GPS time once there is a fix, RTC in between.

## Contributing

Rowers and developers are both welcome. The project is MIT licensed, so you can use it, change it, and send the changes back.

If you row with it, a recorded session is the most useful thing you can share. Turn raw IMU logging on, row a mix of steady pieces, rate changes, light paddling and rough water, then name the session and open an issue. Those files show where the stroke detector misses a catch or counts one twice. A water that is missing from the map library, a mounting trick that keeps OpenRowCoach steady, or a coaching language you want on the screen are welcome too. Another language is a column in `src/i18n.cpp`.

Firmware lives in `src/` and `stick/`, the installer in `web/`. Run
`python tests/test_repository_boundary.py` to check the Git index before committing.
When changing the stroke detector, compare it against the
[offline replay implementation](https://github.com/FusisCaesar/Open-Row-Coach-Analysis/blob/main/tools/replay.py)
and say which recording you used. Submit any required analysis changes separately.

## License

MIT License

Copyright (c) 2026 Marco de Keizer

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
