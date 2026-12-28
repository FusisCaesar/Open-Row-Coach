// WebAssembly entry point of the browser demo. It runs the firmware's own screens (src/ui.cpp and the
// modules it uses) on one thread against a virtual clock. The page calls demo_step() once per animation
// frame and reads the picture out of demo_frame().
#include <M5Unified.h>
#include <emscripten.h>

#include <stdint.h>

#include "demo_clock.h"
#include "metrics.h"
#include "oars.h"
#include "replay.h"
#include "rtclock.h"
#include "settings.h"
#include "startup_ui.h"
#include "sysinfo.h"
#include "training_session.h"
#include "ui.h"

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
    M5.Touch.feed(millis(), current.down, current.x, current.y);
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

EMSCRIPTEN_KEEPALIVE int demo_width() { return W; }
EMSCRIPTEN_KEEPALIVE int demo_height() { return H; }
}
