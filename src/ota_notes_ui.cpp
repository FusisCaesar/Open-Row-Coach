#include "ota_notes_ui.h"

#include "i18n.h"
#include "ota.h"
#include "press_feedback.h"

namespace ota_notes_ui {
namespace {

enum class Mode : uint8_t { Hidden, Offer, Installed };
Mode mode = Mode::Hidden;

constexpr int LEFT = 174, RIGHT = 654, WIDTH = 452, BUTTON_Y = 438, HEIGHT = 88;

void button(M5Canvas& canvas, const Palette& pal, int x, const char* text, bool primary) {
    uint16_t bg = primary ? pal.accent : pal.btn;
    uint16_t fg = primary ? pal.bg : pal.btnText;
    if (press::touch.hit(x, BUTTON_Y, WIDTH, HEIGHT)) {
        bg = press::touch.held ? press::INK : press::AQUA;
        fg = press::touch.held ? TFT_WHITE : press::INK;
    }
    canvas.fillSmoothRoundRect(x, BUTTON_Y, WIDTH, HEIGHT, 22, bg);
    canvas.setFont(&fonts::FreeSansBold18pt7b);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(fg);
    canvas.drawString(text, x + WIDTH / 2, BUTTON_Y + HEIGHT / 2);
    press::outline(canvas, x, BUTTON_Y, WIDTH, HEIGHT, 22);
}

}  // namespace

void offer() { mode = Mode::Offer; }

void showInstalled() {
    if (ota::installedNotesPending()) mode = Mode::Installed;
}

bool visible() { return mode != Mode::Hidden; }

void draw(M5Canvas& canvas, const Palette& pal) {
    canvas.fillSprite(pal.bg);
    char ver[24] = "";
    if (mode == Mode::Offer) ota::availableVersion(ver, sizeof(ver));
    else strlcpy(ver, ota::currentVersion(), sizeof(ver));

    char title[64];
    snprintf(title, sizeof(title),
             mode == Mode::Offer ? i18n::pick("Update to v%s", "Update naar v%s")
                                 : i18n::pick("Updated to v%s", "Bijgewerkt naar v%s"),
             ver);
    canvas.setTextSize(1);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::FreeSansBold18pt7b);
    canvas.setTextColor(pal.fg);
    canvas.drawString(title, 640, 42);
    canvas.setFont(&fonts::FreeSans12pt7b);
    canvas.setTextColor(pal.label);
    canvas.drawString(i18n::pick("What changed", "Wat er verandert"), 640, 82);

    int count = mode == Mode::Offer ? ota::noteCount() : ota::installedNoteCount();
    canvas.setTextDatum(middle_left);
    canvas.setFont(&fonts::FreeSans12pt7b);
    canvas.setTextColor(pal.fg);
    if (!count) {
        canvas.setTextDatum(middle_center);
        canvas.drawString(i18n::pick("This release is ready to install.", "Deze versie is klaar om te installeren."),
                          640, 180);
    }
    for (int i = 0; i < count; ++i) {
        char line[96];
        if (mode == Mode::Offer) ota::note(i, line, sizeof(line));
        else ota::installedNote(i, line, sizeof(line));
        int y = 128 + i * 46;
        canvas.fillCircle(78, y, 5, pal.accent);
        canvas.drawString(line, 102, y);
    }

    if (mode == Mode::Offer) {
        button(canvas, pal, LEFT, i18n::pick("NOT NOW", "NU NIET"), false);
        button(canvas, pal, RIGHT, i18n::pick("INSTALL", "INSTALLEREN"), true);
    } else {
        button(canvas, pal, 640 - WIDTH / 2, i18n::pick("CONTINUE", "VERDER"), true);
    }
}

Action tap(int x, int y) {
    if (mode == Mode::Hidden) return Action::None;
    bool onButton = y >= BUTTON_Y && y < BUTTON_Y + HEIGHT;
    if (mode == Mode::Installed) {
        if (onButton && x >= 640 - WIDTH / 2 && x < 640 + WIDTH / 2) {
            ota::markNotesSeen();
            mode = Mode::Hidden;
            return Action::Dismiss;
        }
        return Action::None;
    }
    if (!onButton) return Action::None;
    if (x >= LEFT && x < LEFT + WIDTH) {
        mode = Mode::Hidden;
        return Action::Dismiss;
    }
    if (x >= RIGHT && x < RIGHT + WIDTH) {
        mode = Mode::Hidden;
        return Action::Install;
    }
    return Action::None;
}

}  // namespace ota_notes_ui
