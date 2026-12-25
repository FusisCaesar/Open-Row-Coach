#include "keyboard.h"
#include "i18n.h"
#include "press_feedback.h"

#include <ctype.h>

#include <algorithm>

namespace osk {
namespace {

constexpr char K_DEL = '\b', K_CAPS = 1, K_CANCEL = 2, K_SAVE = 3, K_CLEAR = 4, K_SYM = 5;
constexpr int KEY_W = 112, KEY_H = 68, KEY_GAP = 8;
constexpr int FIELD_DY = 14, FIELD_H = 64;

char editText[96] = "";
int editMax = 0;
bool caps = true;
bool symbols = false;
bool reveal = false;
Kind kind = Kind::Name;

struct Key {
    int x, y, w, h;
    char code;
    bool hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// Fills `keys`, returns the count. Five rows of ten key widths each.
int layoutKeys(Key* keys, int width, int top) {
    static const char* const LETTERS[] = {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm"};
    static const char* const SYMBOLS[] = {"!@#$%^&*()", "_+-=[]{}|~", ";:'\",.<>/?", "`\\"};
    const char* const* rows = symbols ? SYMBOLS : LETTERS;
    int x0 = (width - (10 * KEY_W + 9 * KEY_GAP)) / 2;
    int n = 0;
    auto add = [&](int row, int col, int span, char code) {
        int y = top + FIELD_DY + FIELD_H + 16 + row * (KEY_H + KEY_GAP);
        keys[n++] = {x0 + col * (KEY_W + KEY_GAP), y, span * KEY_W + (span - 1) * KEY_GAP, KEY_H, code};
    };
    if (kind == Kind::Code) {
        for (int i = 0; i < 9; i++) add(i / 3, 1 + (i % 3) * 2, 2, '1' + i);
        add(3, 1, 2, K_CLEAR);
        add(3, 3, 2, '0');
        add(3, 5, 2, K_DEL);
        add(0, 7, 2, K_CANCEL);
        add(3, 7, 2, K_SAVE);
        return n;
    }
    for (int r = 0; r < 4; r++)
        for (int k = 0; rows[r][k]; k++) add(r, k, 1, rows[r][k]);
    if (!symbols) add(3, 7, 1, '.');
    add(3, 8, 2, K_DEL);
    // The symbol key is on every layout, so "@", ":" and "/" can be typed in names, e-mail and URLs.
    add(4, 0, 2, K_CAPS);
    add(4, 2, 3, kind == Kind::Email ? '@' : ' ');
    add(4, 5, 1, K_CLEAR);
    add(4, 6, 1, K_SYM);
    add(4, 7, 1, K_CANCEL);
    add(4, 8, 2, K_SAVE);
    return n;
}

}  // namespace

void start(const char* current, int maxLen, Kind k) {
    press::touch.cancel();  // the button that opened the editor is not a key
    kind = k;
    symbols = false;
    reveal = false;
    editMax = std::min((int)sizeof(editText) - 1, maxLen);
    strlcpy(editText, current, editMax + 1);
    caps = kind == Kind::Name && editText[0] == '\0';
}

const char* text() { return editText; }

void draw(M5Canvas& cv, int top, const Palette& c, const char* action) {
    int width = cv.width();
    cv.fillRect(0, top, width, cv.height() - top, c.bg);
    int fx = 40, fy = top + FIELD_DY, fw = width - 80;
    cv.fillRoundRect(fx, fy, fw, FIELD_H, 10, TFT_WHITE);
    cv.drawRoundRect(fx, fy, fw, FIELD_H, 10, c.accent);
    cv.setFont(&fonts::FreeSansBold18pt7b);
    cv.setTextSize(1);
    cv.setTextColor(TFT_BLACK);
    cv.setTextDatum(middle_left);
    char mask[sizeof(editText)] = {};
    const char* visible = editText;
    if (kind == Kind::Secret && !reveal) {
        memset(mask, '*', strlen(editText));
        visible = mask;
    }
    while (*visible && cv.textWidth(visible) > fw - 162) ++visible;
    cv.drawString(visible, fx + 20, fy + FIELD_H / 2);
    int cx = fx + 20 + cv.textWidth(visible) + 3;
    cv.fillRect(cx, fy + 14, 3, FIELD_H - 28, c.accent);
    cv.setFont(&fonts::FreeSans12pt7b);
    cv.setTextColor(TFT_DARKGREY);
    cv.setTextDatum(middle_right);
    char left[24];
    if (kind == Kind::Secret) strcpy(left, reveal ? i18n::pick("HIDE", "VERBERG") : i18n::pick("SHOW", "TOON"));
    else snprintf(left, sizeof(left), "%d / %d", (int)strlen(editText), editMax);
    cv.drawString(left, fx + fw - 20, fy + FIELD_H / 2);
    if (kind == Kind::Secret) press::outline(cv, width - 170, fy, 130, FIELD_H, 10);

    Key keys[48];
    int n = layoutKeys(keys, width, top);
    cv.setFont(&fonts::FreeSansBold12pt7b);
    cv.setTextDatum(middle_center);
    for (int i = 0; i < n; i++) {
        char label[24];
        char code = keys[i].code;
        switch (code) {
            case K_DEL: strcpy(label, i18n::pick("DELETE", "WIS")); break;
            case K_CAPS: strcpy(label, symbols ? "abc" : caps ? "abc" : "ABC"); break;
            case K_SYM: strcpy(label, symbols ? "abc" : "SYM"); break;
            case K_CLEAR: strcpy(label, i18n::pick("CLR", "LEEG")); break;
            case K_CANCEL: strcpy(label, i18n::pick("BACK", "TERUG")); break;
            case K_SAVE: strlcpy(label, action ? action : i18n::pick("SAVE", "OPSLAAN"), sizeof(label)); break;
            case ' ': strcpy(label, i18n::pick("SPACE", "SPATIE")); break;
            default:
                label[0] = caps && isalpha((unsigned char)code) ? toupper((unsigned char)code) : code;
                label[1] = '\0';
        }
        const Key& k = keys[i];
        bool lit = code == K_SAVE;
        bool pressed = press::touch.hit(k.x, k.y, k.w, k.h);
        uint16_t bg = lit ? c.accent : c.btn;
        uint16_t fg = lit ? c.bg : c.btnText;
        if (pressed) {
            bg = press::touch.held ? press::INK : press::AQUA;
            fg = press::touch.held ? TFT_WHITE : press::INK;
        }
        cv.fillRoundRect(k.x, k.y, k.w, k.h, 12, bg);
        cv.drawRoundRect(k.x, k.y, k.w, k.h, 12, c.dim);
        press::outline(cv, k.x, k.y, k.w, k.h, 12);
        cv.setTextColor(fg);
        bool large = (pressed && !label[1]) || (kind == Kind::Code && code >= '0' && code <= '9');
        if (large) cv.setFont(&fonts::FreeSansBold18pt7b);
        cv.drawString(label, k.x + k.w / 2, k.y + k.h / 2);
        if (large) cv.setFont(&fonts::FreeSansBold12pt7b);
    }
}

Result tap(int x, int y, int width, int top) {
    if (kind == Kind::Secret && x >= width - 170 && y >= top + FIELD_DY && y < top + FIELD_DY + FIELD_H) {
        reveal = !reveal;
        return Result::None;
    }
    Key keys[48];
    int n = layoutKeys(keys, width, top);
    for (int i = 0; i < n; i++) {
        if (!keys[i].hit(x, y)) continue;
        char code = keys[i].code;
        size_t len = strlen(editText);
        switch (code) {
            case K_DEL:
                if (len) editText[len - 1] = '\0';
                break;
            case K_CAPS:
                if (symbols) symbols = false;
                else caps = !caps;
                break;
            case K_SYM: symbols = !symbols; break;
            case K_CLEAR: editText[0] = '\0'; caps = kind == Kind::Name; break;
            case K_CANCEL:
                press::touch.cancel();
                return Result::Cancel;
            case K_SAVE:
                press::touch.cancel();
                if (kind == Kind::Name)
                    for (int k = (int)len - 1; k >= 0 && editText[k] == ' '; k--) editText[k] = '\0';
                return Result::Save;
            default:
                if ((int)len < editMax &&
                    !(kind == Kind::Name && code == ' ' && (len == 0 || editText[len - 1] == ' ')) &&
                    !((kind == Kind::Plain || kind == Kind::Email) && code == ' ')) {
                    editText[len] = !symbols && caps && isalpha((unsigned char)code) ? toupper((unsigned char)code) : code;
                    editText[len + 1] = '\0';
                    // Names start with one capital, like a phone keyboard. Passwords keep the case.
                    if (kind == Kind::Name && isalpha((unsigned char)code)) caps = false;
                }
        }
        return Result::None;
    }
    return Result::None;
}

}  // namespace osk
