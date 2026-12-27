#include "icons.h"

#include <math.h>

namespace icons {

namespace {

void pencil(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    // Body along the diagonal from bottom-left (tip) to top-right (eraser).
    const float k = 0.70710678f;
    float dx = k, dy = -k;     // along the pencil
    float nx = k, ny = k;      // across it
    float half = 0.24f * u;
    float tipX = cx - 0.85f * u, tipY = cy + 0.85f * u;
    auto pt = [&](float along, float across, int& x, int& y) {
        x = (int)lroundf(tipX + dx * along + nx * across);
        y = (int)lroundf(tipY + dy * along + ny * across);
    };
    int ax, ay, bx, by, ex, ey, fx, fy, tx, ty;
    float bodyStart = 0.55f * u, bodyEnd = 2.35f * u;
    pt(bodyStart, -half, ax, ay);
    pt(bodyStart, half, bx, by);
    pt(bodyEnd, -half, ex, ey);
    pt(bodyEnd, half, fx, fy);
    c.fillTriangle(ax, ay, bx, by, ex, ey, col);
    c.fillTriangle(bx, by, ex, ey, fx, fy, col);
    pt(0, 0, tx, ty);
    c.fillTriangle(tx, ty, ax, ay, bx, by, col);
    // Gap between body and eraser.
    int gx0, gy0, gx1, gy1;
    pt(1.95f * u, -half - 1, gx0, gy0);
    pt(1.95f * u, half + 1, gx1, gy1);
    c.drawWideLine(gx0, gy0, gx1, gy1, 0.06f * u + 1, bg);
}

void trash(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    c.fillRect(cx - 0.3f * u, cy - 0.95f * u, 0.6f * u, 0.22f * u, col);  // handle
    c.fillRect(cx - 0.85f * u, cy - 0.78f * u, 1.7f * u, 0.2f * u, col);  // lid
    int top = cy - 0.48f * u, bot = cy + 0.95f * u;
    int l0 = cx - 0.65f * u, r0 = cx + 0.65f * u, l1 = cx - 0.5f * u, r1 = cx + 0.5f * u;
    c.fillTriangle(l0, top, r0, top, l1, bot, col);
    c.fillTriangle(r0, top, l1, bot, r1, bot, col);
    for (int i = -1; i <= 1; i++) {
        int x = cx + i * 0.3f * u;
        c.drawWideLine(x, cy - 0.25f * u, x, cy + 0.72f * u, 0.06f * u + 0.5f, bg);
    }
}

void download(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    c.fillRect(cx - 0.13f * u, cy - 0.95f * u, 0.26f * u, 0.85f * u, col);
    c.fillTriangle(cx - 0.55f * u, cy - 0.2f * u, cx + 0.55f * u, cy - 0.2f * u, cx, cy + 0.4f * u, col);
    c.fillRect(cx - 0.95f * u, cy + 0.72f * u, 1.9f * u, 0.22f * u, col);
    c.fillRect(cx - 0.95f * u, cy + 0.3f * u, 0.22f * u, 0.5f * u, col);
    c.fillRect(cx + 0.73f * u, cy + 0.3f * u, 0.22f * u, 0.5f * u, col);
}

void upload(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    c.fillRect(cx - 0.13f * u, cy - 0.45f * u, 0.26f * u, 0.85f * u, col);
    c.fillTriangle(cx - 0.55f * u, cy - 0.35f * u, cx + 0.55f * u, cy - 0.35f * u, cx, cy - 0.95f * u, col);
    c.fillRect(cx - 0.95f * u, cy + 0.72f * u, 1.9f * u, 0.22f * u, col);
    c.fillRect(cx - 0.95f * u, cy + 0.3f * u, 0.22f * u, 0.5f * u, col);
    c.fillRect(cx + 0.73f * u, cy + 0.3f * u, 0.22f * u, 0.5f * u, col);
}

void refresh(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float r0 = 0.78f * u, r1 = 0.52f * u, end = 330;
    c.fillArc(cx, cy, r0, r1, 40, end, col);
    float a = end * (float)M_PI / 180, rm = (r0 + r1) / 2;
    float px = cx + cosf(a) * rm, py = cy + sinf(a) * rm;
    float rx = cosf(a), ry = sinf(a);    // radial
    float tx = -sinf(a), ty = cosf(a);   // tangent (direction of travel)
    float w = 0.42f * u, len = 0.45f * u;
    c.fillTriangle(px + rx * w, py + ry * w, px - rx * w, py - ry * w, px + tx * len, py + ty * len, col);
}

void check(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float r = 0.13f * u;
    c.drawWideLine(cx - 0.75f * u, cy, cx - 0.25f * u, cy + 0.5f * u, r, col);
    c.drawWideLine(cx - 0.25f * u, cy + 0.5f * u, cx + 0.8f * u, cy - 0.6f * u, r, col);
}

void sun(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    c.fillSmoothCircle(cx, cy, 0.42f * u, col);
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4;
        c.drawWideLine(cx + cosf(a) * 0.62f * u, cy + sinf(a) * 0.62f * u, cx + cosf(a) * 0.92f * u,
                       cy + sinf(a) * 0.92f * u, 0.07f * u + 0.5f, col);
    }
}

void moon(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    c.fillSmoothCircle(cx, cy, 0.78f * u, col);
    c.fillSmoothCircle(cx + 0.38f * u, cy - 0.3f * u, 0.62f * u, bg);
}

void compass(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    c.drawCircle(cx, cy, 0.88f * u, col);
    c.drawCircle(cx, cy, 0.88f * u - 1, col);
    c.fillTriangle(cx, cy - 0.72f * u, cx - 0.22f * u, cy + 0.08f * u, cx + 0.22f * u, cy + 0.08f * u, col);
    c.fillTriangle(cx, cy + 0.55f * u, cx - 0.14f * u, cy + 0.12f * u, cx + 0.14f * u, cy + 0.12f * u, col);
}

void copySheets(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    float w = 1.2f * u, h = 1.45f * u, rad = 0.16f * u;
    float bx = cx - 0.78f * u, by = cy - 0.88f * u;
    c.drawRoundRect(bx, by, w, h, rad, col);
    c.drawRoundRect(bx + 1, by + 1, w - 2, h - 2, rad, col);
    float fx = cx - 0.42f * u, fy = cy - 0.52f * u;
    c.fillSmoothRoundRect(fx, fy, w, h, rad, bg);
    c.drawRoundRect(fx, fy, w, h, rad, col);
    c.drawRoundRect(fx + 1, fy + 1, w - 2, h - 2, rad, col);
}

void routeMark(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float x0 = cx - 0.7f * u, x1 = cx, x2 = cx + 0.7f * u;
    float y0 = cy + 0.32f * u, y1 = cy - 0.22f * u, y2 = cy + 0.18f * u;
    float t = 0.1f * u + 0.5f;
    c.drawWideLine(x0, y0, x1, y1, t, col);
    c.drawWideLine(x1, y1, x2, y2, t, col);
    float r = 0.34f * u;
    c.fillSmoothCircle(x0, y0, r, col);
    c.fillSmoothCircle(x1, y1, r, col);
    c.fillSmoothCircle(x2, y2, r, col);
}

// Boat hull pointing `up` (bow at the top) or down (bow at the bottom, a head at the stern).
void boat(M5Canvas& c, float cx, float cy, float u, uint16_t col, bool bowUp) {
    float dir = bowUp ? -1.0f : 1.0f;
    float tipY = cy + dir * 0.78f * u;
    float backY = cy - dir * 0.55f * u;
    float half = 0.42f * u;
    c.fillTriangle(cx, tipY, cx - half, backY, cx + half, backY, col);
    if (!bowUp) c.fillSmoothCircle(cx, backY - 0.22f * u, 0.16f * u, col);
}

void home(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    c.fillTriangle(cx - 0.98f * u, cy - 0.02f * u, cx + 0.98f * u, cy - 0.02f * u, cx, cy - 0.92f * u, col);
    c.fillRect(cx - 0.68f * u, cy - 0.04f * u, 1.36f * u, 0.9f * u, col);
    c.fillRect(cx - 0.17f * u, cy + 0.32f * u, 0.34f * u, 0.54f * u, bg);
}

void mapPin(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    c.fillSmoothCircle(cx, cy - 0.28f * u, 0.58f * u, col);
    c.fillTriangle(cx - 0.52f * u, cy - 0.02f * u, cx + 0.52f * u, cy - 0.02f * u, cx, cy + 0.95f * u, col);
    c.fillSmoothCircle(cx, cy - 0.3f * u, 0.22f * u, bg);
}

void gauge(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float oy = cy + 0.5f * u;
    c.fillArc(cx, oy, 1.0f * u, 0.76f * u, 180, 360, col);
    c.fillRect(cx - 1.0f * u, oy, 2.0f * u, 0.2f * u, col);
    c.drawWideLine(cx, oy, cx + 0.5f * u, oy - 0.62f * u, 0.18f * u + 0.5f, col);
    c.fillSmoothCircle(cx, oy, 0.22f * u, col);
}

void strokeCurve(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float t = 0.14f * u + 0.5f;
    float baseY = cy + 0.62f * u;
    c.drawWideLine(cx - 0.95f * u, baseY, cx + 0.95f * u, baseY, 0.1f * u + 0.5f, col);
    float px = cx - 0.85f * u, py = baseY;
    for (int i = 1; i <= 24; i++) {
        float f = i / 24.0f;
        float x = cx - 0.85f * u + 1.7f * u * f;
        float y = baseY - 1.4f * u * powf(fmaxf(sinf((float)M_PI * f), 0.0f), 0.75f) * (1.0f - 0.3f * f);
        c.drawWideLine(px, py, x, y, t, col);
        px = x;
        py = y;
    }
}

void crew(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    for (int k = 0; k < 2; k++) {
        float x = cx + (k == 0 ? -0.42f : 0.42f) * u;
        c.fillSmoothCircle(x, cy - 0.38f * u, 0.3f * u, col);
        c.fillArc(x, cy + 0.86f * u, 0.0f, 0.66f * u, 180, 360, col);
    }
}

void chart(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float t = 0.1f * u + 0.5f;
    float lx = cx - 0.85f * u, by = cy + 0.8f * u;
    c.drawWideLine(lx, cy - 0.85f * u, lx, by, t, col);
    c.drawWideLine(lx, by, cx + 0.95f * u, by, t, col);
    float xs[4] = {-0.55f, -0.1f, 0.3f, 0.8f}, ys[4] = {0.35f, -0.15f, 0.1f, -0.6f};
    for (int i = 0; i < 3; i++)
        c.drawWideLine(cx + xs[i] * u, cy + ys[i] * u, cx + xs[i + 1] * u, cy + ys[i + 1] * u, 0.14f * u + 0.5f, col);
    for (int i = 0; i < 4; i++) c.fillSmoothCircle(cx + xs[i] * u, cy + ys[i] * u, 0.17f * u, col);
}

void list(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    for (int i = 0; i < 3; i++) {
        float y = cy + (i - 1) * 0.58f * u;
        c.fillSmoothCircle(cx - 0.72f * u, y, 0.13f * u, col);
        c.fillSmoothRoundRect(cx - 0.4f * u, y - 0.1f * u, 1.3f * u, 0.2f * u, 0.1f * u, col);
    }
}

void stopwatch(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float oy = cy + 0.15f * u;
    c.fillArc(cx, oy, 0.82f * u, 0.62f * u, 0, 360, col);
    c.fillRect(cx - 0.2f * u, cy - 0.97f * u, 0.4f * u, 0.18f * u, col);
    c.fillRect(cx - 0.07f * u, cy - 0.8f * u, 0.14f * u, 0.18f * u, col);
    c.drawWideLine(cx, oy, cx + 0.3f * u, oy - 0.3f * u, 0.14f * u + 0.5f, col);
    c.fillSmoothCircle(cx, oy, 0.13f * u, col);
}

void gear(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4;
        c.drawWideLine(cx + cosf(a) * 0.55f * u, cy + sinf(a) * 0.55f * u, cx + cosf(a) * 0.86f * u, cy + sinf(a) * 0.86f * u,
                       0.24f * u, col);
    }
    c.fillSmoothCircle(cx, cy, 0.62f * u, col);
    c.fillSmoothCircle(cx, cy, 0.26f * u, bg);
}

void heart(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    c.fillSmoothCircle(cx - 0.4f * u, cy - 0.3f * u, 0.5f * u, col);
    c.fillSmoothCircle(cx + 0.4f * u, cy - 0.3f * u, 0.5f * u, col);
    c.fillTriangle(cx - 0.88f * u, cy - 0.1f * u, cx + 0.88f * u, cy - 0.1f * u, cx, cy + 0.9f * u, col);
}

void fob(M5Canvas& c, float cx, float cy, float u, uint16_t col, uint16_t bg) {
    c.fillSmoothRoundRect(cx - 0.55f * u, cy - 0.92f * u, 1.1f * u, 1.84f * u, 0.32f * u, col);
    c.fillSmoothCircle(cx, cy - 0.34f * u, 0.3f * u, bg);
    c.fillSmoothCircle(cx, cy + 0.42f * u, 0.18f * u, bg);
}

void power(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float oy = cy + 0.12f * u;
    c.fillArc(cx, oy, 0.82f * u, 0.6f * u, 300, 360, col);
    c.fillArc(cx, oy, 0.82f * u, 0.6f * u, 0, 240, col);
    c.drawWideLine(cx, cy - 0.9f * u, cx, cy - 0.02f * u, 0.22f * u, col);
}

void bluetooth(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float w = 0.49f * u, h = 0.9f * u, r = 0.11f * u;
    c.drawWideLine(cx, cy - h, cx, cy + h, r, col);
    for (int side : {-1, 1}) {
        float dy = side * h;
        c.drawWideLine(cx, cy + dy, cx + w, cy + dy / 2, r, col);
        c.drawWideLine(cx + w, cy + dy / 2, cx - w, cy - dy / 2, r, col);
    }
}

void wifi(M5Canvas& c, float cx, float cy, float u, uint16_t col) {
    float base = cy + 0.58f * u;
    for (int i = 0; i < 3; ++i) {
        float r = (0.53f + i * 0.36f) * u;
        c.fillArc(cx, base, r, r - 0.19f * u, 218, 322, col);
    }
    c.fillSmoothCircle(cx, base, 0.16f * u, col);
}

}  // namespace

void draw(M5Canvas& c, Icon icon, int cx, int cy, int size, uint16_t color, uint16_t bg) {
    float u = size / 2.0f;
    switch (icon) {
        case Icon::Pencil: pencil(c, cx, cy, u, color, bg); break;
        case Icon::Trash: trash(c, cx, cy, u, color, bg); break;
        case Icon::Download: download(c, cx, cy, u, color); break;
        case Icon::Upload: upload(c, cx, cy, u, color); break;
        case Icon::Refresh: refresh(c, cx, cy, u, color); break;
        case Icon::Check: check(c, cx, cy, u, color); break;
        case Icon::Plus:
            c.fillRect(cx - 0.8f * u, cy - 0.12f * u, 1.6f * u, 0.24f * u, color);
            c.fillRect(cx - 0.12f * u, cy - 0.8f * u, 0.24f * u, 1.6f * u, color);
            break;
        case Icon::Minus: c.fillRect(cx - 0.8f * u, cy - 0.12f * u, 1.6f * u, 0.24f * u, color); break;
        case Icon::Sun: sun(c, cx, cy, u, color); break;
        case Icon::Moon: moon(c, cx, cy, u, color, bg); break;
        case Icon::Compass: compass(c, cx, cy, u, color); break;
        case Icon::BoatBow: boat(c, cx, cy, u, color, true); break;
        case Icon::BoatHead: boat(c, cx, cy, u, color, false); break;
        case Icon::Locate:
            c.drawCircle(cx, cy, 0.72f * u, color);
            c.drawCircle(cx, cy, 0.72f * u - 1, color);
            c.fillSmoothCircle(cx, cy, 0.16f * u, color);
            c.drawWideLine(cx, cy - 0.92f * u, cx, cy - 0.58f * u, 0.08f * u + 0.5f, color);
            c.drawWideLine(cx, cy + 0.58f * u, cx, cy + 0.92f * u, 0.08f * u + 0.5f, color);
            c.drawWideLine(cx - 0.92f * u, cy, cx - 0.58f * u, cy, 0.08f * u + 0.5f, color);
            c.drawWideLine(cx + 0.58f * u, cy, cx + 0.92f * u, cy, 0.08f * u + 0.5f, color);
            break;
        case Icon::Copy: copySheets(c, cx, cy, u, color, bg); break;
        case Icon::Route: routeMark(c, cx, cy, u, color); break;
        case Icon::Home: home(c, cx, cy, u, color, bg); break;
        case Icon::MapPin: mapPin(c, cx, cy, u, color, bg); break;
        case Icon::Gauge: gauge(c, cx, cy, u, color); break;
        case Icon::StrokeCurve: strokeCurve(c, cx, cy, u, color); break;
        case Icon::Crew: crew(c, cx, cy, u, color); break;
        case Icon::Chart: chart(c, cx, cy, u, color); break;
        case Icon::List: list(c, cx, cy, u, color); break;
        case Icon::Stopwatch: stopwatch(c, cx, cy, u, color); break;
        case Icon::Gear: gear(c, cx, cy, u, color, bg); break;
        case Icon::Heart: heart(c, cx, cy, u, color); break;
        case Icon::Fob: fob(c, cx, cy, u, color, bg); break;
        case Icon::Power: power(c, cx, cy, u, color); break;
        case Icon::Bluetooth: bluetooth(c, cx, cy, u, color); break;
        case Icon::Wifi: wifi(c, cx, cy, u, color); break;
    }
}

void drawBattery(M5Canvas& c, int cx, int cy, int width, int level, uint16_t color, uint16_t bg) {
    int x = cx - width / 2, h = width / 2, y = cy - h / 2;
    int edge = width / 14, body = width - 2 * edge;
    c.fillRoundRect(x, y, body, h, 2 * edge, color);
    c.fillRect(x + body, cy - h / 4, 2 * edge, h / 2, color);
    c.fillRoundRect(x + edge, y + edge, body - 2 * edge, h - 2 * edge, edge, bg);
    if (level > 0) {
        int fill = ((body - 4 * edge) * level + 99) / 100;
        c.fillRect(x + 2 * edge, y + 2 * edge, fill, h - 4 * edge, color);
    }
}

void drawSwitch(M5Canvas& c, int x, int y, int w, int h, bool set, uint16_t on, uint16_t off, uint16_t knob) {
    c.fillSmoothRoundRect(x, y, w, h, h / 2, set ? on : off);
    int r = h / 2 - 6;
    int kx = set ? x + w - h / 2 : x + h / 2;
    c.fillSmoothCircle(kx, y + h / 2, r, knob);
}

}  // namespace icons
