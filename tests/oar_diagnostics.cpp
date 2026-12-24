// g++ -std=c++17 -Isrc tests/oar_diagnostics.cpp -o /tmp/oar_diag && /tmp/oar_diag
#include "oar_test.h"
#include <cassert>
#include <cstring>

using namespace oartest;

static oars::Probe sample(int id, float roll = 0, float tilt = -8) {
    oars::Probe p;
    p.id = p.packet.id = id;
    p.generation = 1;
    p.sweep = 1;
    p.zeroed = true;
    p.ageMs = p.diagnosticAgeMs = 0;
    p.packet.magic = oarproto::MAGIC;
    p.packet.version = oarproto::DIAGNOSTIC;
    p.packet.flags = oarproto::DIAG_STILL;
    p.packet.up[0] = lroundf(sinf(tilt*RAD)*16384);
    p.packet.up[1] = lroundf(cosf(tilt*RAD)*sinf(roll*RAD)*16384);
    p.packet.up[2] = lroundf(cosf(tilt*RAD)*cosf(roll*RAD)*16384);
    return p;
}

static void protocol() {
    uint8_t ad[31] = {2,1,6,27,0xff,0xff,0xff};
    auto d = sample(0x7217).packet;
    d.ms = 101;
    d.raw[1] = -512;
    memcpy(ad+7, &d, sizeof(d));
    oarproto::Diagnostic decoded;
    oarproto::Packet v1;
    oarproto::Packet2 v2;
    assert(oarproto::parse(ad,sizeof(ad),decoded));
    assert(decoded.id == d.id && decoded.ms == 101 && decoded.raw[1] == -512);
    assert(!oarproto::parse(ad,sizeof(ad),v1) && !oarproto::parse(ad,sizeof(ad),v2));
    assert(!oarproto::parse(ad,sizeof(ad)-1,decoded));
    ad[8] = oarproto::VERSION_2;
    assert(oarproto::parse(ad,sizeof(ad),v2) && !oarproto::parse(ad,sizeof(ad),decoded));
}

static void geometry() {
    auto flat = sample(1,179);
    auto square = sample(1,-91);
    auto high = sample(1,179,asinf(sinf(-8*RAD)+10.f/177)/RAD);
    auto ref = pose(flat,0);
    assert(fabsf(ref.tilt+8) < .01f);
    assert(fabsf(pose(flat,1).tilt-8) < .01f);
    assert(fabsf(relative(pose(square,0),ref,{}).turn-90) < .01f);
    auto cm = relative(pose(high,0),ref,{});
    assert(fabsf(cm.blade-10) < .02f && fabsf(cm.grip+840.f/177) < .02f);
    assert(!isfinite(relative(pose(high,0),{},{}).blade));
    assert(!isfinite(pose(flat,4).tilt));
    flat.diagnosticAgeMs = MAX_AGE+1;
    assert(!fresh(flat) && !isfinite(pose(flat,0).tilt));
    Window w;
    w.add({179.9f,179.9f,1},100);
    w.add({-179.9f,-179.9f,1},200);
    assert(fabsf(w.mean.roll-180) < .01f);
}

static void preview() {
    auto p = sample(1,-35,12);
    p.tilt = p.feather = NAN;  // no learned stroke yet
    auto v = liveView(p,0,{}, {},24,false);
    assert(v.source==LiveView::Raw && fabsf(v.tilt-12)<.01f && fabsf(v.face+35)<.01f);
    assert(!isfinite(v.blade) && !isfinite(v.grip));
    assert(liveView(p,0,{}, {},24,true).source==LiveView::Raw);
    auto flat = pose(sample(1,-125,12),0);
    v = liveView(p,0,flat,{},24,false);
    assert(v.source==LiveView::Waterline && fabsf(v.face-90)<.01f && fabsf(v.blade)<.01f);
    p.feather = 25;
    p.tilt = 0;
    v = liveView(p,0,flat,{},24,true);
    assert(v.source==LiveView::Stick && v.face==65 && v.blade==24);
    p = sample(1,30,75);
    v = liveView(p,0,{}, {},24,false);
    assert(fabsf(v.tilt-75)<.01f && fabsf(v.face-30)<.01f && !isfinite(pose(p,0).tilt));
    p = sample(1,0,90);
    v = liveView(p,0,{}, {},24,false);
    assert(fabsf(v.tilt-90)<.01f && !isfinite(v.face));
    p.diagnosticAgeMs = MAX_AGE+1;
    v = liveView(p,0,{}, {},24,false);
    assert(!isfinite(v.tilt) && !isfinite(v.face));
}

static void wizard() {
    Test t;
    t.mask = 3;
    oars::Probe p[2] = {sample(1),sample(2)};
    for (int k=0;k<2;++k) {
        t.channel[k].axis=0;
        t.channel[k].id=k+1;
        t.channel[k].generation=1;
    }
    uint32_t now = UINT32_MAX-2000;
    auto tick = [&](bool change=true, int64_t hull=0) {
        now += 200;
        if (change) for (auto& s : p) s.packet.ms = now;
        return t.tick(now,int64_t(now)*1000,p,hull);
    };
    t.start(now);
    for (int i=0;i<16;++i) assert(!tick());
    assert(t.state==Measuring);
    for (int i=0;i<15;++i) assert(!tick(false));
    assert(t.channel[0].hold.n == 1);
    p[1].packet.flags = 0;
    assert(!tick() && t.channel[0].hold.n==0);
    p[1] = sample(2);
    for (int i=0;i<8;++i) assert(!tick());
    p[1].ageMs=500;
    assert(!tick() && t.channel[0].hold.n==0);
    p[1].ageMs=0;
    for (int i=0;i<10;++i) assert(!tick());
    assert(tick() && t.state==Captured);
    assert(!tick() && t.channel[1].results[Water].samples==11);
    t.advance(false);
    auto capture = [&]() {
        t.start(now);
        for (int i=0;i<30;++i) if (tick()) return;
        assert(false);
    };
    p[0].zeroed=false;
    capture();
    assert(t.channel[0].results[Across].check==Unknown);
    assert(t.channel[1].results[Across].check==Pass);
    t.advance(false);
    p[0]=sample(1,81);
    p[1]=sample(2,90);
    capture();
    assert(t.channel[0].results[Square].check==Review && t.channel[1].results[Square].check==Pass);
    p[0]=sample(1,90);
    capture();
    assert(t.attempt==2 && t.channel[0].results[Square].check==Pass);
    t.advance(false);
    for (int k=0;k<2;++k) p[k]=sample(k+1,0,asinf(sinf(-8*RAD)+10.f/177)/RAD);
    capture();
    assert(t.channel[0].results[Ten].check==Pass);
    t.advance(false);
    p[1]=sample(2,0,asinf(sinf(-8*RAD)+20.f/177)/RAD);
    capture();
    assert(t.channel[0].results[Twenty].check==Review && t.channel[1].results[Twenty].check==Pass);
    t.advance(false);
    t.start(now);
    for (int i=0;i<18;++i) assert(!tick());
    p[0].generation++;
    assert(!tick() && t.interrupted && !t.available(p));
    // Return both blades to the water before starting the rotation test.
    // The first flat sample is part of the tilt range too.
    p[0]=sample(1);
    p[1]=sample(2);
    t.start(now);
    for (int i=0;i<18;++i) assert(!tick());
    for (int i=0;i<10;++i) {
        p[0]=sample(1,90,-2);
        p[1]=sample(2,90);
        assert(!tick());
        p[0]=sample(1);
        p[1]=sample(2);
        assert(tick()==(i==9));
    }
    assert(t.channel[0].results[Rotate].check==Review && t.channel[1].results[Rotate].check==Pass);
    t.advance(false);
    t.start(now);
    for (int i=0;i<16;++i) assert(!tick());
    for (int i=0;i<20;++i) {
        now+=2400;
        int64_t h = int64_t(now)*1000;
        p[0].catchUs=h-1200000;
        p[0].finishUs=h-50000;
        p[1].catchUs=h-10000;
        p[1].finishUs=h+1000000;
        assert(tick(true,h)==(i==19));
    }
    assert(t.channel[0].results[Row].check==Review && t.channel[1].results[Row].check==Pass);
    t.advance(false);
    assert(t.step==Done && !t.available(p));
}

static void singleSide() {
    Test t;
    t.mask = 2;
    oars::Probe p[2] = {{},sample(2)};
    auto& side = t.channel[1];
    side.axis = 0;
    side.id = 2;
    side.generation = 1;
    assert(t.available(p));
    t.advance(true);
    assert(side.results[Water].check == Skipped);
    while (t.step != Rotate) t.advance(true);
    assert(!t.available(p));  // cannot count rotations without a flat reference
    t.advance(true);
    assert(t.available(p));
    t.start(0);
    assert(!t.tick(3000,3000000,p,0));
    for (int i=1; i<=20; ++i) {
        int64_t h = 3000000 + 2500000*i;
        assert(!t.tick(h/1000,h,p,h));
    }
    // Missing stick strokes must not be reported as zero inversions and a pass.
    assert(t.tick(58000,58000000,p,55500000));
    assert(t.hullCount==20 && side.results[Row].check==Unknown);
}

int main() {
    protocol();
    geometry();
    preview();
    wizard();
    singleSide();
}
