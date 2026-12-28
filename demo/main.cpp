// WebAssembly entry point of the browser demo. It runs the firmware's own screens (src/ui.cpp and the
// modules it uses) on one thread against a virtual clock. The page calls demo_step() once per animation
// frame and reads the picture out of demo_frame().
#include <M5Unified.h>
#include <emscripten.h>

#include <stdint.h>
#include <stdio.h>

#include "demo_clock.h"
#include "i18n.h"
#include "map_data.h"
#include "metrics.h"
#include "oars.h"
#include "replay.h"
#include "rtclock.h"
#include "settings.h"
#include "startup_ui.h"
#include "sysinfo.h"
#include "training_session.h"
#include "ui.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-dev"
#endif
#ifndef FW_BUILD
#define FW_BUILD "nogit"
#endif

namespace {

constexpr int W = 1280, H = 720;
constexpr uint32_t TICK_MS = 10;  // the firmware loop sleeps 10 ms between passes
constexpr uint32_t SPLASH_MS = 1500;

struct Pointer {
    bool down;
    int x, y;
};
constexpr int QUEUE = 64;
Pointer queue[QUEUE];
int qHead = 0, qTail = 0;
Pointer current = {false, 0, 0};

uint8_t* rgba = nullptr;
bool ready = false;

// Language and theme the page asks for; applied at start and whenever they change.
int wantLang = 0;
int wantDay = 0;

void applyPrefs() {
    Settings& s = settings::get();
    s.lang = (uint8_t)(wantLang == 1 ? Lang::Nl : Lang::En);
    s.dayTheme = wantDay != 0;
    i18n::set((Lang)s.lang);
}

// Touch runs on the visitor's own time. At 4x a 100 ms click would last 400 ms of tablet time and count as a
// long press, so the touch clock advances 1/speed as fast as the tablet's.
int speed = 1;
uint64_t touchUs = 0;

uint32_t bootMs = 0;
bool startupSkipped = false;

void tick() {
    // The first-run pages (sign in, Wi-Fi, firmware check) need a network. Show the splash, then go on
    // to the rowing screens as "Row offline" does.
    if (!startupSkipped && millis() - bootMs >= SPLASH_MS) {
        startupSkipped = true;
        startup::dismiss();
    }
    if (qHead != qTail) {
        current = queue[qTail];
        qTail = (qTail + 1) % QUEUE;
    }
    touchUs += TICK_MS * 1000ull / (uint32_t)speed;
    M5.Touch.feed((uint32_t)(touchUs / 1000), current.down, current.x, current.y);
    demo::replayTick();
    rtclock::update();
    metrics::update();
    training::session::update();
    oars::update();
    sysinfo::update();
    ui::loop();
}

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE int demo_init() {
    if (ready) return 0;
    M5.Display.setColorDepth(16);
    M5.Display.createSprite(W, H);
    M5.Display.fillScreen(TFT_BLACK);
    rgba = (uint8_t*)malloc((size_t)W * H * 4);
    settings::begin();
    // The first-run welcome asks Basic or Advanced and waits for a choice; the demo starts as an
    // Advanced tablet so the coaching and crew screens are there.
    settings::get().modeChosen = true;
    settings::get().advanced = true;
    settings::get().crewBowUp = true;  // the crew as seen from above, rowing up the screen
    settings::get().pipMode = 2;  // Home shows the map in its corner; PIP cycles it off
    applyPrefs();
    mapdata::begin();  // finds /map/tromp.rmap, which the build bundles in place of the SD card
    demo::replayBegin();
    ui::splash();
    ui::begin();
    bootMs = millis();
    ready = true;
    return 0;
}

EMSCRIPTEN_KEEPALIVE void demo_pointer(int down, int x, int y) {
    int next = (qHead + 1) % QUEUE;
    if (next == qTail) return;
    queue[qHead] = {down != 0, x, y};
    qHead = next;
}

// Moves the virtual clock forward by `ms` and runs the firmware loop at its own pace. A step shorter
// than one loop pass is carried over, so the tablet's clock keeps up with the page's.
EMSCRIPTEN_KEEPALIVE void demo_step(int ms) {
    static int carry = 0;
    if (!ready || ms <= 0) return;
    carry += ms;
    while (carry >= (int)TICK_MS) {
        carry -= TICK_MS;
        demo::lastPass = carry < (int)TICK_MS;
        demo::leadMs = demo::lastPass ? carry : 0;
        demo::advanceUs(TICK_MS * 1000ull);
        tick();
    }
}

EMSCRIPTEN_KEEPALIVE uint32_t demo_millis() { return millis(); }

// The canvas holds RGB565 with the bytes swapped; the page wants RGBA.
EMSCRIPTEN_KEEPALIVE const uint8_t* demo_frame() {
    const uint8_t* src = (const uint8_t*)M5.Display.getBuffer();
    uint8_t* dst = rgba;
    for (int i = 0; i < W * H; i++) {
        uint16_t v = (uint16_t)(src[0] << 8 | src[1]);
        src += 2;
        uint8_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
        dst[0] = (r << 3) | (r >> 2);
        dst[1] = (g << 2) | (g >> 4);
        dst[2] = (b << 3) | (b >> 2);
        dst[3] = 255;
        dst += 4;
    }
    return rgba;
}

// Language (0 English, 1 Dutch) and theme (0 night, 1 day). May be called before demo_init.
EMSCRIPTEN_KEEPALIVE void demo_prefs(int lang, int day) {
    wantLang = lang;
    wantDay = day;
    if (!ready) return;
    applyPrefs();
    ui::refresh();
}

// The theme the tablet is showing: the menu's own theme button changes it too.
// How many times faster than real time the page runs the tablet (1, 2 or 4).
EMSCRIPTEN_KEEPALIVE void demo_set_speed(int times) { speed = times < 1 ? 1 : times > 8 ? 8 : times; }

EMSCRIPTEN_KEEPALIVE int demo_theme() { return settings::get().dayTheme ? 1 : 0; }

// The language the tablet is showing: its Efficiency and Stroke screens have an EN/NL button of their own.
EMSCRIPTEN_KEEPALIVE int demo_lang() { return settings::get().lang == (uint8_t)Lang::Nl ? 1 : 0; }

// 1 once the tablet's menu asked to restart or power off; the page then starts a fresh tablet.
EMSCRIPTEN_KEEPALIVE int demo_restart_requested() { return demo::restartFlag ? 1 : 0; }

EMSCRIPTEN_KEEPALIVE const char* demo_firmware() {
    static char text[48];
    snprintf(text, sizeof(text), "v%s (%s)", FW_VERSION, FW_BUILD);
    return text;
}

EMSCRIPTEN_KEEPALIVE int demo_width() { return W; }
EMSCRIPTEN_KEEPALIVE int demo_height() { return H; }
}
