#pragma once

#include <M5Unified.h>

#include "i18n.h"
#include "palette.h"

// The face of one bottom button, drawn into a canvas of height btnH from x to x + w. Shared by
// ui.cpp and the host render of the screens.
namespace buttonface {

inline void draw(M5Canvas& c, const Palette& p, int btnH, int x, int w, const char* label, bool enabled, bool lit,
                 bool armed) {
    if (armed) label = i18n::pick("CONFIRM", "BEVESTIG");
    c.fillRoundRect(x, 8, w, btnH - 16, 18, armed ? p.warn : lit ? p.accent : enabled ? p.btn : p.bg);
    c.drawRoundRect(x, 8, w, btnH - 16, 18, p.dim);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextSize(1);
    if (c.textWidth(label) > w - 16) c.setFont(&fonts::FreeSansBold12pt7b);
    if (c.textWidth(label) > w - 8) c.setFont(&fonts::FreeSansBold9pt7b);
    c.setTextColor(armed ? TFT_WHITE : lit ? p.bg : enabled ? p.btnText : p.dim);
    c.setTextDatum(middle_center);
    c.drawString(label, x + w / 2, btnH / 2);
}

}  // namespace buttonface
