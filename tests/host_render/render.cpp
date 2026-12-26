// Host render of the Training screens: runs the firmware's own screen code (training_ui.cpp,
// overview.h, button_face.h) on the host with the real M5GFX software renderer and writes a
// 1280x720 frame as a PPM. Not a device capture; see build.sh.
//
//   render <scene> <out.ppm> [day|night] [en|nl]
#include <M5Unified.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "../../src/button_face.h"
#include "../../src/display_fb.h"
#include "../../src/i18n.h"
#include "../../src/metrics.h"
#include "../../src/navigation.h"
#include "../../src/nvs_backup.h"
#include "../../src/overview.h"
#include "../../src/palette.h"
#include "../../src/training_session.h"
#include "../../src/training_store.h"
#include "../../src/training_ui.h"

M5Object M5;
static uint32_t g_ms = 100000;
uint32_t millis() { return g_ms; }

namespace {

constexpr int W = 1280, H = 720, BAR_H = 56, BTN_Y = 620, BTN_W = 256, BTN_H = 100;

const Palette DAY{TFT_WHITE, TFT_BLACK, 0x31A6, 0x001F, 0xC618, 0xDEFB, TFT_BLACK, 0xC000, 0x0400};
const Palette NIGHT{TFT_BLACK, TFT_WHITE, 0xAD55, TFT_YELLOW, 0x39E7, 0x2124, TFT_WHITE, TFT_RED, TFT_GREEN};
Palette pal = DAY;

M5Canvas frame(&M5.Display);
M5Canvas btnC(&M5.Display);
metrics::View g_metrics;

// ---- scripted session platform ------------------------------------------------

class Fake : public training::Platform {
public:
    int64_t us = 1000000;
    training::Sensors s;
    bool rec = false;
    int lapNo = 1;
    int64_t nowUs() override { return us; }
    training::Sensors sensors() override { return s; }
    bool recording() override { return rec; }
    bool startRecording() override {
        rec = true;
        return true;
    }
    void stopRecording() override { rec = false; }
    void lap() override { lapNo++; }
    int lapNumber() override { return lapNo; }
    void note(const char*, const char*) override {}
};
Fake fake;
training::Session instance(fake);

}  // namespace

namespace nvs_backup {
void markDirty() {}
}  // namespace nvs_backup

namespace metrics {
View view() { return g_metrics; }
}  // namespace metrics

namespace training {
namespace session {
ArmResult arm(const Program& p) { return instance.arm(p); }
void cancel() { instance.cancel(); }
bool active() { return instance.active(); }
bool ownsSession() { return instance.ownsSession(); }
bool finished() { return instance.finished(); }
void dismiss() { instance.dismiss(); }
View view() { return instance.view(); }
const Controller& controller() { return instance.controller(); }
void update() { instance.update(); }
void onCatch(int64_t t) { instance.onCatch(t); }
void beforeStop(int64_t t) { instance.beforeStop(t); }
bool blocksStart() { return instance.blocksStart(); }
bool blocksLap() { return instance.blocksLap(); }
}  // namespace session
}  // namespace training

namespace fb {
void push(M5Canvas& canvas, int x, int y) { canvas.pushSprite(&frame, x, y); }
}  // namespace fb

namespace {

// Rowing at a steady pace: a catch every strokeS seconds, GPS distance at speed m/s.
void row(double seconds, double strokeS, double speed, bool gps = true) {
    static double sinceCatch = 0;
    for (double t = 0; t < seconds; t += 0.1) {
        fake.us += 100000;
        g_ms += 100;
        fake.s.gpsValid = gps;
        if (gps) fake.s.distanceM += speed * 0.1;
        fake.s.hrValid = true;
        fake.s.hr = 150;
        sinceCatch += 0.1;
        if (sinceCatch >= strokeS) {
            sinceCatch = 0;
            instance.onCatch(fake.us);
        }
        instance.update();
    }
}

void liveReading(float split, float rate, float dps, int hr) {
    g_metrics.state = metrics::State::Running;
    g_metrics.split = split;
    g_metrics.rate = rate;
    g_metrics.dps = dps;
    g_metrics.hr = hr;
}

void tap(int x, int y) {
    trainingui::tap(x, y + BAR_H);
    trainingui::draw(true);
}

void bottom(int i) {
    trainingui::Button b = trainingui::button(i);
    if (!b.enabled) return;
    if (i == 4) {
        trainingui::back();
    } else {
        trainingui::buttonTap(i);
    }
    trainingui::draw(true);
}

void chrome(const char* label, trainingui::Button (*buttons)(int)) {
    frame.fillRect(0, 0, W, BAR_H, pal.bg);
    frame.drawFastHLine(0, BAR_H - 1, W, pal.dim);
    frame.setFont(&fonts::FreeSansBold12pt7b);
    frame.setTextSize(1);
    frame.setTextDatum(middle_center);
    frame.setTextColor(pal.label);
    frame.drawString(label, W / 2, BAR_H / 2);
    for (int i = 0; i < 5; i++) {
        trainingui::Button b = buttons(i);
        btnC.fillSprite(pal.bg);
        buttonface::draw(btnC, pal, BTN_H, 8, BTN_W - 16, b.label, b.enabled, b.lit, false);
        btnC.pushSprite(&frame, i * BTN_W, BTN_Y);
    }
}

trainingui::Button overviewButtons(int i) {
    trainingui::Button b;
    if (i == 4) b = {i18n::pick("CLOSE", "SLUIT"), true, false, false, 0};
    return b;
}

void savePpm(const char* path, int y0, int h) {
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, h);
    for (int y = y0; y < y0 + h; y++)
        for (int x = 0; x < W; x++) {
            RGBColor p = frame.readPixelRGB(x, y);
            fputc(p.r, f);
            fputc(p.g, f);
            fputc(p.b, f);
        }
    fclose(f);
}

int failures = 0;
#define EXPECT(cond)                                                      \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL render.cpp:%d: %s\n", __LINE__, #cond);          \
            failures++;                                                   \
        }                                                                 \
    } while (0)

// Drives the real screens by touch: tab switching, the New exercise editor with its save, and
// that ARM and STOP behave as before. Exit status is the number of failures.
int selfTest() {
    const int tabY = 82;
    auto tab = [&](int i, int count) { tap((2 * i + 1) * W / (2 * count), tabY); };
    trainingui::enter();
    trainingui::draw(true);
    EXPECT(trainingui::tab() == 0);
    tab(1, 3);
    EXPECT(trainingui::tab() == 1);
    tab(2, 3);
    EXPECT(trainingui::tab() == 2);
    EXPECT(!trainingui::button(0).enabled && !trainingui::button(1).enabled);
    tab(0, 3);
    EXPECT(trainingui::tab() == 0);

    // New exercise: three tabs; the length, goal and second goal are set on their own tab.
    tab(2, 3);
    tap(W * 3 / 4, 250);
    EXPECT(trainingui::tab() == 0);
    EXPECT(strcmp(trainingui::button(0).label, "SAVE") == 0);
    tap(763, 282);  // STROKES
    tab(1, 3);
    EXPECT(trainingui::tab() == 1);
    tap(638, 178);  // RATE
    tab(2, 3);
    EXPECT(trainingui::tab() == 2);
    tap(1160, 178);  // HEART RATE as the second target
    tab(0, 3);
    EXPECT(trainingui::tab() == 0);
    tab(3, 4);  // no fourth tab in the exercise editor: the tap lands on the last tab
    EXPECT(trainingui::tab() == 0 || trainingui::tab() == 2);
    tab(0, 3);
    bottom(0);
    EXPECT(training_store::libraryCount() == 1);
    const training::Exercise* e = training_store::libraryAt(0);
    EXPECT(e && e->type == training::LengthType::Strokes);
    EXPECT(e && e->primary.metric == training::Metric::Rate);
    EXPECT(e && e->secondary.metric == training::Metric::HeartRate);
    EXPECT(trainingui::tab() == 1);  // back on the Exercises tab, with the new exercise listed

    // A second exercise with the same name is refused and nothing is added.
    tab(2, 3);
    tap(W * 3 / 4, 250);
    bottom(0);
    EXPECT(training_store::libraryCount() == 1);
    trainingui::back();
    trainingui::back();
    trainingui::draw(true);
    EXPECT(trainingui::tab() == 1);

    // A step of a program has a fourth tab for repeats and recovery.
    tab(0, 3);
    tap(300, 300);  // the Mixed example
    bottom(3);      // EDIT
    tap(914, 89);   // the pencil of the first step
    tab(3, 4);
    EXPECT(trainingui::tab() == 3);
    tab(1, 4);
    EXPECT(trainingui::tab() == 1);
    trainingui::back();  // to the program editor
    trainingui::back();  // asks to confirm discarding the copy
    g_ms += 5000;
    trainingui::back();
    EXPECT(!trainingui::back());  // at the menu: the caller leaves the screen
    trainingui::draw(true);

    // ARM starts the lead-in; STOP needs its confirmation id and ends the training.
    tap(300, 300);
    EXPECT(strcmp(trainingui::button(0).label, "ARM") == 0);
    bottom(0);
    EXPECT(training::session::active());
    EXPECT(trainingui::button(0).confirm && trainingui::button(0).id != 0);
    trainingui::buttonTap(0);
    EXPECT(!training::session::active());
    printf("%s\n", failures ? "selftest failed" : "selftest ok");
    return failures;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string scene = argv[1];
    const char* out = argv[2];
    if (argc > 3 && !strcmp(argv[3], "night")) pal = NIGHT;
    i18n::set(argc > 4 && !strcmp(argv[4], "nl") ? Lang::Nl : Lang::En);
    const char* tag = "HOST RENDER of the tab5_sim screen code (software renderer, not a device capture)";

    M5.Display.setColorDepth(16);
    frame.setColorDepth(16);
    frame.createSprite(W, H);
    btnC.setColorDepth(16);
    btnC.createSprite(BTN_W, BTN_H);
    frame.fillSprite(pal.bg);

    training_store::begin();
    trainingui::begin(0, BAR_H, W, BTN_Y - BAR_H);
    trainingui::setColors(pal);

    int crop = H;
    if (scene == "selftest") return selfTest();
    if (scene == "overview") {
        navigation::Screens screens{false, false};
        navigation::Screen tiles[navigation::MAX_TILES];
        int n = screens.menu(tiles);
        M5Canvas c(&M5.Display);
        c.setColorDepth(16);
        c.createSprite(W, BTN_Y - BAR_H);
        c.fillSprite(pal.bg);
        overview::drawTiles(c, pal, tiles, n, navigation::Screen::Home);
        c.pushSprite(&frame, 0, BAR_H);
        chrome(tag, overviewButtons);
        crop = BAR_H + 3 * overview::GAP + 2 * overview::TILE_H + overview::GAP;
    } else if (scene == "overview9") {
        navigation::Screens screens{true, true};
        navigation::Screen tiles[navigation::MAX_TILES];
        int n = screens.menu(tiles);
        M5Canvas c(&M5.Display);
        c.setColorDepth(16);
        c.createSprite(W, BTN_Y - BAR_H);
        c.fillSprite(pal.bg);
        overview::drawTiles(c, pal, tiles, n, navigation::Screen::Home);
        c.pushSprite(&frame, 0, BAR_H);
        chrome(tag, overviewButtons);
        crop = BAR_H + 3 * overview::GAP + 2 * overview::TILE_H + overview::GAP;
    } else {
        trainingui::enter();
        trainingui::draw(true);
        const int tabY = 52 + 30;
        auto tab = [&](int i, int count) { tap((2 * i + 1) * W / (2 * count), tabY); };
        auto newExercise = [&]() {
            tab(2, 3);
            tap(W * 3 / 4, 250);
        };
        if (scene == "menu-exercises") {
            tab(1, 3);
        } else if (scene == "menu-new") {
            tab(2, 3);
        } else if (scene == "exercise" || scene == "exercise-goal" || scene == "exercise-secondary") {
            newExercise();
            if (scene == "exercise-goal") tab(1, 3);
            if (scene == "exercise-secondary") {
                tab(2, 3);
                tap(W - 24 - 190 * 3 / 2, 82 + 68 + 16 + 35);
            }
        } else if (scene != "menu") {
            // The Mixed example is the first example program, below the empty My programs hint.
            tap(300, 300);
        }
        if (scene == "edit" || scene == "step" || scene == "step-repeats") {
            bottom(3);
            if (scene != "edit") {
                tap(914, 89 + 68 - 68);
                if (scene == "step-repeats") tab(3, 4);
            }
        } else if (scene == "lead" || scene == "work" || scene == "recovery" || scene == "results") {
            bottom(0);  // ARM
            liveReading(0, 0, 0, 0);
            row(0.5, 99, 0);
            if (scene == "lead") {
                row(5, 2.4, 4.1);
            } else {
                row(16, 2.4, 4.1);
                if (scene == "work") {
                    row(60, 2.4, 4.1);
                    liveReading(128.0f, 24.6f, 9.5f, 151);
                } else if (scene == "recovery") {
                    row(150, 2.4, 4.1);
                    liveReading(0, 0, 0, 150);
                    row(0.1, 99, 0);
                    row(40, 2.4, 0.0);
                } else {
                    for (int i = 0; i < 2000 && instance.active(); i++) row(2, 2.4, 4.1);
                }
            }
        }
        trainingui::draw(true);
        const char* tags = tag;
        chrome(tags, trainingui::button);
    }
    savePpm(out, 0, crop);
    return 0;
}
