// Host render of the Map screen: runs the firmware's own map drawing (map_view.cpp) with the real
// M5GFX software renderer, a .rmap file read from disk and a recorded track, and writes a
// 1280x720 frame as a PPM. Not a device capture; see build_map.sh.
//
//   render_map <map.rmap> <track.csv> <out.ppm> [day|night] [metres-per-pixel] [csv-row]
// The CSV needs elapsed_s,utc,lat,lon,... columns (the S0047 per-second export). The boat is drawn
// at the chosen row (default: the last one) with the track up to that row behind it.
#include <M5Unified.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "../../src/i18n.h"
#include "../../src/map_data.h"
#include "../../src/map_view.h"
#include "../../src/track.h"

M5Object M5;
uint32_t millis() { return 100000; }

namespace {
mapdata::Map cur;
std::vector<track::Point> trackPts;
std::vector<mapdata::Feature> features;
std::vector<mapdata::Ring> rings;
std::vector<int32_t> points;

double metersPerDegLon(double lat) { return 111320.0 * cos(lat * M_PI / 180.0); }

template <typename T>
T take(const uint8_t*& p) {
    T v;
    memcpy(&v, p, sizeof(T));
    p += sizeof(T);
    return v;
}

// Same layout as mapdata::loadFile on the device.
bool loadRmap(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    std::vector<uint8_t> raw;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) raw.insert(raw.end(), buf, buf + n);
    fclose(f);
    const uint8_t* p = raw.data();
    if (raw.size() < 84 || memcmp(p, "RMAP", 4) != 0) return false;
    p += 8;
    cur.originLat = take<double>(p);
    cur.originLon = take<double>(p);
    for (int i = 0; i < 4; i++) cur.bbox[i] = take<int32_t>(p);
    memcpy(cur.name, p, 32);
    cur.name[31] = 0;
    p += 32;
    uint32_t nf = take<uint32_t>(p), nr = take<uint32_t>(p), np = take<uint32_t>(p);
    features.resize(nf);
    rings.resize(nr ? nr : 1);
    points.resize((size_t)np * 2 + 2);
    uint32_t ri = 0, pi = 0;
    for (uint32_t i = 0; i < nf; i++) {
        mapdata::Feature& ft = features[i];
        ft.kind = take<uint8_t>(p);
        ft.flags = take<uint8_t>(p);
        ft.widthDm = take<uint16_t>(p);
        for (int k = 0; k < 4; k++) ft.bbox[k] = take<int32_t>(p);
        uint8_t len = take<uint8_t>(p);
        memset(ft.name, 0, sizeof(ft.name));
        memcpy(ft.name, p, len < sizeof(ft.name) - 1 ? len : sizeof(ft.name) - 1);
        p += len;
        ft.ringCount = take<uint16_t>(p);
        ft.ringFirst = ri;
        for (uint16_t r = 0; r < ft.ringCount; r++) {
            uint16_t pc = take<uint16_t>(p);
            rings[ri].first = pi;
            rings[ri].count = pc;
            ri++;
            memcpy(&points[(size_t)pi * 2], p, (size_t)pc * 8);
            p += (size_t)pc * 8;
            pi += pc;
        }
    }
    cur.features = features.data();
    cur.featureCount = (int)nf;
    cur.rings = rings.data();
    cur.ringCount = (int)ri;
    cur.points = points.data();
    cur.pointPairCount = (int)pi;
    cur.valid = true;
    return true;
}

bool loadTrack(const char* path, int upTo, double& lat, double& lon, float& course) {
    FILE* f = fopen(path, "r");
    if (!f) return false;
    char line[512];
    if (!fgets(line, sizeof(line), f)) return false;
    int row = 0;
    while (fgets(line, sizeof(line), f)) {
        if (upTo >= 0 && row > upTo) break;
        char* tok = strtok(line, ",");
        tok = strtok(nullptr, ",");
        char* la = strtok(nullptr, ",");
        char* lo = strtok(nullptr, ",");
        if (!tok || !la || !lo) continue;
        trackPts.push_back({atof(la), atof(lo)});
        row++;
    }
    fclose(f);
    if (trackPts.size() < 2) return false;
    track::Point a = trackPts[trackPts.size() - 2], b = trackPts.back();
    lat = b.lat;
    lon = b.lon;
    double dy = b.lat - a.lat, dx = (b.lon - a.lon) * cos(b.lat * M_PI / 180.0);
    course = fmodf((float)(atan2(dx, dy) * 180.0 / M_PI) + 360.0f, 360.0f);
    return true;
}
}  // namespace

namespace mapdata {
Guard::Guard() {}
Guard::~Guard() {}
const Map& current() { return cur; }
bool loaded() { return cur.valid; }
int fileCount() { return cur.valid ? 1 : 0; }
bool project(double lat, double lon, int32_t& x, int32_t& y) {
    if (!cur.valid) return false;
    x = (int32_t)lround((lon - cur.originLon) * metersPerDegLon(cur.originLat) * 10.0);
    y = (int32_t)lround((lat - cur.originLat) * 111320.0 * 10.0);
    return true;
}
bool centerLatLon(double& lat, double& lon) {
    if (!cur.valid) return false;
    lat = cur.originLat + (cur.bbox[1] + cur.bbox[3]) / 20.0 / 111320.0;
    lon = cur.originLon + (cur.bbox[0] + cur.bbox[2]) / 20.0 / metersPerDegLon(cur.originLat);
    return true;
}
}  // namespace mapdata

namespace track {
int count() { return (int)trackPts.size(); }
Point get(int i) { return trackPts[i]; }
}  // namespace track

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: render_map <map.rmap> <track.csv> <out.ppm> [day|night] [m/px] [row]\n");
        return 2;
    }
    bool day = !(argc > 4 && !strcmp(argv[4], "night"));
    float mpp = argc > 5 && argv[5][0] ? (float)atof(argv[5]) : 0.5f;
    int row = argc > 6 && argv[6][0] ? atoi(argv[6]) : -1;
    if (!loadRmap(argv[1])) {
        fprintf(stderr, "cannot read map %s\n", argv[1]);
        return 1;
    }
    mapview::View v;
    float course = 0;
    if (!loadTrack(argv[2], row, v.lat, v.lon, course)) {
        fprintf(stderr, "cannot read track %s\n", argv[2]);
        return 1;
    }
    v.course = course;
    v.haveFix = true;
    v.metersPerPixel = mpp;
    v.orientation = mapview::NorthUp;
    v.day = day;
    v.showControls = true;

    M5.Display.setColorDepth(16);
    M5Canvas c(&M5.Display);
    c.setColorDepth(16);
    c.createSprite(1280, 720);
    mapview::begin();
    mapview::render(c, v);

    FILE* out = fopen(argv[3], "wb");
    fprintf(out, "P6\n1280 720\n255\n");
    for (int y = 0; y < 720; y++)
        for (int x = 0; x < 1280; x++) {
            RGBColor px = c.readPixelRGB(x, y);
            uint8_t rgb[3] = {px.r, px.g, px.b};
            fwrite(rgb, 1, 3, out);
        }
    fclose(out);
    return 0;
}
