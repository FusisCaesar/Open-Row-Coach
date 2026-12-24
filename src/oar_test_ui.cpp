#include "oar_test_ui.h"

#include "board.h"
#include "logger.h"
#include "metrics.h"
#include "oar_test.h"
#include "press_feedback.h"

namespace oartestui {
namespace {
using namespace oartest;

// Reuse the 1280 x 564 content sprite and the normal session controls.
struct Button {
    int x, y, w, h = 56;
    bool hit(int px, int py) const { return px >= x && px < x+w && py >= y && py < y+h; }
    void draw(M5Canvas& c, const Palette& p, const char* label, bool lit=false, bool enabled=true) const {
        c.fillSmoothRoundRect(x,y,w,h,10,lit && enabled ? p.accent : p.btn);
        c.setTextDatum(middle_center);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(!enabled ? p.dim : lit ? p.bg : p.btnText);
        c.drawString(label,x+w/2,y+h/2);
        if (enabled) press::outline(c,x,y,w,h,10);
    }
};
constexpr Button SELECT{332,6,240}, SOURCE{588,6,204}, SETUP{808,6,195}, GUIDE{1019,6,241};
constexpr Button START{16,490,296,62}, RETRY{330,490,296,62}, SKIP{644,490,296,62}, NEXT{958,490,306,62};
constexpr Button AXIS[] = {{464,78,150},{1104,78,150}};
constexpr const char* instructions[] = {
    "Bladen plat op het water. Houd de boot in balans.",
    "Riemen dwars op de boot. Houd de bladen plat.",
    "Bladen opgedraaid, bovenrand op de waterlijn.",
    "Platte bladen: midden 10 cm boven water. Gebruik een maatlat.",
    "Platte bladen: midden 20 cm boven water. Gebruik een maatlat.",
    "Start plat. Draai 10x op en af op vaste hoogte. Houd elke stand 1 s.",
    "Roei 20 normale halen. Wacht na de laatste haal op de meting."
};
constexpr const char* titles[] = {"Waterlijn", "Dwars", "Opgedraaid", "10 cm", "20 cm", "Draaien", "Roeien"};
constexpr const char* units[] = {"gr", "gr", "gr", "cm", "cm", "gr", "verdacht"};

int seat = -1, sides = 0, session = -1;
bool guide = false, setup = false, reported = false, writeError = false;
Test test;
oars::Probe input[2];
uint32_t logged[2]{};
int total = 288, inboard = 88, bladeLength = 46, pin = 24, sensor = -15;

struct Setting { const char* name; int* value; int lo, hi; };
const Setting settings[] = {
    {"Riemlengte", &total, 200, 450}, {"Binnenhendel", &inboard, 50, 160},
    {"Bladlengte", &bladeLength, 25, 75}, {"Dol boven water", &pin, 10, 55},
    {"Sensor vanaf dol (- = binnen)", &sensor, -150, 200}
};
Button adjust(int i, bool plus) { return {plus ? 1096 : 740, 90+i*76, 128, 60}; }

const char* side(int k) { return sides == 1 ? "single" : k ? "starboard" : "port"; }
const char* sideNL(int k) { return sides == 1 ? "RIEM" : k ? "STUURBOORD" : "BAKBOORD"; }
void read() {
    for (int k=0; k<sides; ++k)
        input[k] = oars::probe(seat, sides == 1 ? oars::Side::Single :
                              k ? oars::Side::Starboard : oars::Side::Port);
}
bool recording() { return logger::sessionOpen() && logger::sessionNumber() == session; }
bool same(int k) {
    return input[k].id == test.channel[k].id && input[k].generation == test.channel[k].generation;
}

// The reference is deliberately separate from the stick's own three angles.
// Snapshot pose columns are the stable means; packet columns remain verbatim.
void logEvent(int k, const char* event, const Result* result=nullptr) {
    if (!recording() || !test.uses(k)) return;
    const auto& p = input[k];
    const Channel& a = test.channel[k];
    bool ok = fresh(p) && same(k);
    const auto d = ok ? p.packet : oarproto::Diagnostic{};
    Pose q = result && result->samples && test.step < Rotate ? result->mean : ok ? pose(p,a.axis) : Pose{};
    Reading v = relative(q, a.results[Water].mean, test.rig);
    char line[240];
    int n = snprintf(line,sizeof(line),
        "%.3f,%d,%04X,%s,%s,%d,%s,%lu,%lu,%u,%s,%d,%d,%d,%d,%d,%d,%s,%d,%d,%d,"
        "%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%d,%.2f,%s,%d\n",
        board::nowS(),seat+1,a.id,side(k),names[test.step],test.attempt,event,
        (unsigned long)d.ms,(unsigned long)(ok ? p.stickMs : 0),d.flags,axes[a.axis],
        d.up[0],d.up[1],d.up[2],d.shaft[0],d.shaft[1],d.shaft[2],
        !ok ? "none" : d.flags & oarproto::DIAG_GYRO ? "gyro" : "accel",d.raw[0],d.raw[1],d.raw[2],
        q.sweep,ok ? p.feather : NAN,ok ? p.tilt : NAN,v.turn,q.tilt,v.blade,v.grip,
        result ? result->samples : 0,result ? result->value : NAN,result ? checks[result->check] : "",ok && p.zeroed);
    if (n < 0 || n >= (int)sizeof(line)) writeError = true;
    else logger::write(logger::Stream::OarDiag,line);
}
void event(const char* name, bool result=false) {
    if (test.step == Done) return;
    for (int k=0; k<sides; ++k)
        logEvent(k,name,result ? &test.channel[k].results[test.step] : nullptr);
}
void leaveGuide() {
    if (guide && test.active()) event("cancel");
    guide = false;
    test.state = Ready;
    test.step = Water;
}

void beginGuide() {
    if (!logger::sessionOpen() || !test.mask) return;
    for (int k=0; k<sides; ++k) if (test.uses(k) && !fresh(input[k])) return;
    session = logger::sessionNumber();
    writeError = false;
    test.step = Water;
    test.attempt = 0;
    test.state = Ready;
    test.interrupted = false;
    guide = true;
    reported = false;
    for (int k=0; k<sides; ++k) {
        Channel& a = test.channel[k];
        int axis = a.axis;
        a = Channel{};
        a.axis = axis;
        a.id = input[k].id;
        a.generation = input[k].generation;
        logged[k] = 0;
    }
    char rig[100];
    snprintf(rig,sizeof(rig),"seat=%d total=%d inboard=%d blade=%d pin=%d sensor=%d cm",
             seat+1,total,inboard,bladeLength,pin,sensor);
    metrics::note("oar_test",rig);
    event("begin");
}

void text(M5Canvas& c,int x,int y,uint16_t color,const char* s,bool bold=false) {
    c.setTextDatum(middle_left);
    if (bold) c.setFont(&fonts::FreeSansBold12pt7b);
    else c.setFont(&fonts::FreeSans12pt7b);
    c.setTextColor(color);
    c.drawString(s,x,y);
}
void number(M5Canvas& c,const Palette& p,int x,int y,const char* label,float v) {
    char value[24] = "--";
    if (isfinite(v)) snprintf(value,sizeof(value),"%.1f",v);
    text(c,x,y,p.label,label);
    c.setTextDatum(middle_right);
    c.setFont(&fonts::FreeSansBold18pt7b);
    if (c.textWidth(value) > 88) c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextColor(p.fg);
    c.drawString(value,x+177,y);
}
void line(M5Canvas& c,int x,int y,int length,float deg,uint16_t color) {
    if (!isfinite(deg)) return;
    int dx = lroundf(length*cosf(deg*RAD)), dy = lroundf(length*sinf(deg*RAD));
    c.drawLine(x,y,x+dx,y-dy,color);
    c.drawLine(x,y+1,x+dx,y-dy+1,color);
    c.fillCircle(x+dx,y-dy,5,color);
}
const char* phase(const oars::Probe& p) {
    if (!fresh(p)) return "--";
    uint8_t flags = p.packet.flags;
    return flags & oarproto::DIAG_STILL ? "Stil" : flags & oarproto::DIAG_DRIVE ? "Haal" :
           flags & oarproto::DIAG_RECOVERY ? "Herstel" : "--";
}
void drawSensor(M5Canvas& c,const Palette& p,int k) {
    int x = k*640+22;
    const auto& s = input[k];
    const auto& a = test.channel[k];
    char buf[112];
    bool online = s.ageMs <= 350;
    bool diag = fresh(s);
    bool valid = same(k) && test.uses(k);
    snprintf(buf,sizeof(buf),"%s   %04X",sideNL(k),s.id);
    text(c,x,100,p.fg,buf,true);
    if (!s.id || !online || (guide && !test.uses(k))) {
        text(c,x,162,p.label,!s.id ? "Niet gekoppeld" : !online ? "Offline" : "Niet geselecteerd");
        return;
    }
    if (guide && !valid) {
        text(c,x,162,p.warn,"Sensor herstart of gewijzigd. Start test opnieuw.");
        return;
    }
    char battery[12] = "--";
    if (s.battery >= 0) snprintf(battery,sizeof(battery),"%d%%",s.battery);
    snprintf(buf,sizeof(buf),"%s   %d dBm   %s%s",battery,s.rssi,phase(s),
             diag && s.packet.flags & oarproto::DIAG_REC ? "   REC 100 Hz" : "");
    text(c,x,137,p.label,buf);
    snprintf(buf,sizeof(buf),"As  %s",axes[a.axis]);
    AXIS[k].draw(c,p,buf,false,!guide && diag);
    Pose flat = valid ? a.results[Water].mean : Pose{};
    auto view = liveView(s,a.axis,flat,test.rig,pin,reported);
    bool raw = view.source == LiveView::Raw;
    bool stick = view.source == LiveView::Stick;
    number(c,p,x,187,"Slag",s.sweep);
    number(c,p,x+209,187,stick ? "Blad" : raw ? "Rol" : "Draai",view.turn);
    number(c,p,x+420,187,"Helling",view.tilt);
    if (raw) {
        text(c,x,237,p.warn,diag ? "Meetas: niet gekalibreerd" : "Wacht op meetas",true);
    } else {
        number(c,p,x,237,"Blad cm",view.blade);
        number(c,p,x+209,237,"Hand cm",view.grip);
    }
    snprintf(buf,sizeof(buf),"%s",s.zeroed ? "Nul ingesteld" : "Geen nul");
    text(c,x+420,237,s.zeroed ? p.ok : p.label,buf);
    // Top, side and end views. Geometry is schematic, values above are not clipped.
    int y=303;
    c.drawFastHLine(x+20,y,136,p.dim);
    line(c,x+88,y,42,k || sides==1 ? s.sweep : 180-s.sweep,p.accent);
    c.fillCircle(x+88,y,4,p.fg);
    if (raw) {
        // Horizontal guide through the pivot, not an assumed waterline.
        c.drawFastHLine(x+226,y,136,p.dim);
        line(c,x+294,y,-26,view.tilt,p.fg);
        line(c,x+294,y,42,view.tilt,p.accent);
        c.fillCircle(x+294,y,4,p.fg);
    } else if (isfinite(view.blade)) {
        c.drawFastHLine(x+202,y+12,185,p.label);
        int dy = (int)fmaxf(-26,fminf(50,view.blade));
        c.drawLine(x+224,y-12,x+362,y+12-dy,p.fg);
        c.fillCircle(x+362,y+12-dy,5,p.accent);
        c.fillCircle(x+224,y-12,4,p.fg);
    }
    c.drawCircle(x+505,y,42,p.dim);
    line(c,x+505,y,33,view.face,p.accent);
    line(c,x+505,y,-33,view.face,raw ? p.fg : p.accent);
    text(c,x+50,363,p.label,"Boven");
    text(c,x+280,363,p.label,"Zij");
    if (diag && !stick && !isfinite(view.face)) text(c,x+449,363,p.warn,"As verticaal");
    else text(c,x+483,363,p.label,"Kop");
    if (guide) return;
    if (!diag) {
        text(c,x,412,p.warn,"Diagnose vereist sticks3_cal of vers signaal.");
        return;
    }
    const auto& d = s.packet;
    snprintf(buf,sizeof(buf),"Zwaartekracht   %+.3f   %+.3f   %+.3f",d.up[0]/16384.,d.up[1]/16384.,d.up[2]/16384.);
    text(c,x,405,p.label,buf);
    if (d.flags & oarproto::DIAG_AXIS)
        snprintf(buf,sizeof(buf),"Geleerde as      %+.3f   %+.3f   %+.3f",d.shaft[0]/127.,d.shaft[1]/127.,d.shaft[2]/127.);
    else snprintf(buf,sizeof(buf),"Geleerde as      nog geen meting");
    text(c,x,435,p.label,buf);
    bool gyro = d.flags & oarproto::DIAG_GYRO;
    float scale = gyro ? 16 : 2048;
    snprintf(buf,sizeof(buf),"%s   %+.2f   %+.2f   %+.2f",gyro ? "Gyro (gr/s)" : "Accel (g)",
             d.raw[0]/scale,d.raw[1]/scale,d.raw[2]/scale);
    text(c,x,465,p.fg,buf);
}

void resultText(M5Canvas& c,const Palette& p,int x,int y,int k,Step step) {
    if (!test.uses(k)) return;
    const auto& r = test.channel[k].results[step];
    char buf[64];
    const char* status = r.check==Pass ? "OK" : r.check==Review ? "Controle" :
                         r.check==Skipped ? "Overgeslagen" : step==Water ? "Referentie" : "Onbekend";
    if (isfinite(r.value)) snprintf(buf,sizeof(buf),"%.1f %s   %s",r.value,units[step],status);
    else snprintf(buf,sizeof(buf),"%s",status);
    text(c,x,y,r.check==Pass ? p.ok : r.check==Review ? p.warn : p.label,buf,true);
}

void drawGuide(M5Canvas& c,const Palette& p) {
    char buf[120];
    if (test.step == Done) {
        text(c,24,103,p.label,"Resultaten",true);
        for (int k=0;k<sides;++k) if (test.uses(k)) text(c,360+k*435,103,p.fg,sideNL(k),true);
        for (int i=0; i<Done; ++i) {
            int y=153+i*46;
            text(c,24,y,p.fg,titles[i]);
            for (int k=0; k<sides; ++k) resultText(c,p,360+k*435,y,k,Step(i));
        }
        snprintf(buf,sizeof(buf),"S%04d  /  oardiag.csv   -   Geen correcties toegepast.",session);
        if (!writeError) text(c,24,518,p.label,buf);
        else text(c,24,518,p.warn,"SD-schrijffout. Controleer het bestand.");
        NEXT.draw(c,p,"Sluiten",true);
        return;
    }
    snprintf(buf,sizeof(buf),"%d/7   %s",test.step+1,instructions[test.step]);
    text(c,24,401,p.fg,buf,true);
    if (test.state == Captured) {
        for (int k=0;k<sides;++k) resultText(c,p,24+k*640,450,k,test.step);
    } else {
        if (!recording()) snprintf(buf,sizeof(buf),"Sessie gestopt. Sluit de test en start opnieuw.");
        else if (test.interrupted) snprintf(buf,sizeof(buf),"Signaal onderbroken. Herhaal deze stap.");
        else if (test.step==Rotate && !test.available(input)) snprintf(buf,sizeof(buf),"Controleer signaal, as en watermeting.");
        else if (!test.available(input)) snprintf(buf,sizeof(buf),"Controleer verbinding en as. Na herstart: nieuwe test.");
        else if (test.state==Countdown) {
            uint32_t elapsed = millis()-test.started;
            snprintf(buf,sizeof(buf),"Start over %lu s",(unsigned long)(elapsed<WAIT_MS ? 3-elapsed/1000 : 0));
        }
        else if (test.state==Ready) snprintf(buf,sizeof(buf),"Tik op Start. Daarna heb je 3 seconden.");
        else if (test.step==Row) snprintf(buf,sizeof(buf),"Halen Tab5: %d / 20   -   wacht op de riemsensoren",test.hullCount);
        else if (test.step==Rotate) {
            if (test.mask==3) snprintf(buf,sizeof(buf),"Bakboord: %d / 10     Stuurboord: %d / 10",
                    test.channel[0].motion.turns,test.channel[1].motion.turns);
            else snprintf(buf,sizeof(buf),"Volledige cycli: %d / 10",test.channel[test.mask==2].motion.turns);
        }
        else {
            uint32_t ms = HOLD_MS;
            for (int k=0;k<sides;++k) if (test.uses(k)) {
                const auto& w = test.channel[k].hold;
                if (w.duration < ms) ms = w.duration;
            }
            snprintf(buf,sizeof(buf),"Houd stil   %.1f / 2.0 s   -   automatische opname",ms*.001f);
        }
        text(c,24,450,p.accent,buf);
    }
    bool able = recording() && test.available(input) && !writeError;
    START.draw(c,p,test.active() ? "Annuleren" : "Start",true,test.active() || (test.state==Ready && able));
    RETRY.draw(c,p,"Herhaal",false,able && test.state==Captured);
    SKIP.draw(c,p,"Overslaan",false,recording() && test.state==Ready && !writeError);
    NEXT.draw(c,p,test.step==Row ? "Resultaten" : "Volgende",true,test.state==Captured && !writeError);
}
}  // namespace

bool visible() { return seat >= 0; }
void open(int index,bool sculling) {
    seat=index;
    sides=sculling ? 2 : 1;
    setup=guide=writeError=false;
    test=Test{};
    test.rig={total-inboard-bladeLength*.5f,inboard-4.f};
    read();
    unsigned paired=0;
    for (int k=0;k<sides;++k) {
        if (input[k].id) paired |= 1u<<k;
        if (fresh(input[k])) test.mask |= 1u<<k;
    }
    if (!test.mask) test.mask=paired;
    reported = !fresh(input[0]) && (sides==1 || !fresh(input[1]));
}
void close() { leaveGuide(); seat=-1; }
bool back() {
    if (setup) setup=false;
    else if (guide) leaveGuide();
    else return false;
    return true;
}
void tap(int x,int y) {
    read();
    if (SETUP.hit(x,y) && !guide) { setup=!setup; return; }
    if (setup) {
        for (int i=0;i<5;++i) {
            const auto& s=settings[i];
            if (adjust(i,false).hit(x,y) && *s.value>s.lo) --*s.value;
            if (adjust(i,true).hit(x,y) && *s.value<s.hi) ++*s.value;
        }
        test.rig={total-inboard-bladeLength*.5f,inboard-4.f};
        return;
    }
    if (SOURCE.hit(x,y)) { reported=!reported; return; }
    if (GUIDE.hit(x,y)) {
        if (guide) leaveGuide();
        else beginGuide();
        return;
    }
    if (!guide) {
        if (SELECT.hit(x,y) && sides==2 && input[0].id && input[1].id) test.mask=test.mask%3+1;
        for (int k=0;k<sides;++k) if (AXIS[k].hit(x,y) && fresh(input[k])) {
            auto& a=test.channel[k];
            int axis=(a.axis+1)%6;
            a=Channel{};
            a.axis=axis;
            reported=false;
        }
        return;
    }
    if (test.step==Done) {
        if (NEXT.hit(x,y)) leaveGuide();
        return;
    }
    if (START.hit(x,y) && test.active()) {
        event("cancel");
        test.state=Ready;
        return;
    }
    if (!recording() || writeError) return;
    if (test.state==Ready && SKIP.hit(x,y)) {
        event("skip");
        test.advance(true);
    } else if (NEXT.hit(x,y) && test.state==Captured) {
        test.advance(false);
    } else if (((START.hit(x,y) && test.state==Ready) || (RETRY.hit(x,y) && test.state==Captured))
               && test.available(input)) {
        test.start(millis());
        event("start");
    }
}

void update() {
    if (!visible()) return;
    read();
    if (!guide) return;
    if (logger::diagnosticError() && logger::sessionNumber()==session) writeError=true;
    if (!recording() || writeError) {
        if (test.active()) test.state=Ready;
        return;
    }
    if (test.step==Done) return;
    for (int k=0;k<sides;++k) if (test.uses(k) && same(k) && fresh(input[k]) && logged[k]!=input[k].packet.ms) {
        logged[k]=input[k].packet.ms;
        logEvent(k,test.state==Measuring ? "sample" : "live");
    }
    if (!test.active()) return;
    if (test.tick(millis(),board::nowUs(),input,metrics::view().lastCatchUs)) {
        event("snapshot",true);
        if (!logger::flushAll(350) || logger::diagnosticError()) writeError=true;
    } else if (test.interrupted) event("interrupted");
}

void draw(M5Canvas& c,const Palette& p) {
    c.fillSprite(p.bg);
    c.setTextSize(1);
    char buf[104];
    snprintf(buf,sizeof(buf),"RIEMDETAILS   /   %d",seat+1);
    text(c,22,34,p.fg,buf,true);
    c.drawFastHLine(0,69,1280,p.dim);
    SETUP.draw(c,p,setup ? "Terug" : "Afstelling",setup,!guide);
    if (setup) {
        for (int i=0;i<5;++i) {
            const auto& s=settings[i];
            int y=120+i*76;
            text(c,25,y,p.fg,s.name,true);
            snprintf(buf,sizeof(buf),"%d cm",*s.value);
            text(c,925,y,p.accent,buf,true);
            adjust(i,false).draw(c,p,"-",false,*s.value>s.lo);
            adjust(i,true).draw(c,p,"+",false,*s.value<s.hi);
        }
        text(c,24,504,p.label,"Tijdelijk. Sensormaat alleen voor het logboek. Handpunt: 4 cm vanaf uiteinde.");
        return;
    }
    SELECT.draw(c,p,test.mask==3 ? "Beide" : sideNL(test.mask==2),false,
                !guide && sides==2 && input[0].id && input[1].id);
    SOURCE.draw(c,p,reported ? "Bron: stick" : "Bron: meetas",!reported);
    bool ready = logger::sessionOpen() && test.mask;
    for (int k=0;k<sides;++k) if (test.uses(k) && !fresh(input[k])) ready=false;
    GUIDE.draw(c,p,guide ? "Test sluiten" : "Test starten",true,guide || ready);
    if (!guide || test.step!=Done) {
        if (sides==2) c.drawFastVLine(640,80,guide ? 300 : 391,p.dim);
        for (int k=0;k<sides;++k) drawSensor(c,p,k);
    }
    if (guide) {
        drawGuide(c,p);
        if (writeError && test.step!=Done) {
            c.fillRect(0,428,1280,49,p.bg);
            text(c,22,451,p.warn,"SD-schrijffout. Controleer de kaart en start een nieuwe sessie.",true);
        }
    } else {
        text(c,22,503,p.label,reported ? "Stick: geschatte hoogten boven water. Bij ontbrekende hoeken zie je de meetas als die beschikbaar is."
            : "Meetas: live helling en rol. Na de watermeting zie je draai en hoogte vanaf plat op water.");
        text(c,22,541,p.accent,!logger::sdReady() ? "Geen SD-kaart. Alleen live weergave." :
             !logger::sessionOpen() ? "Druk onderaan op START voor een opname. Kies daarna Test starten." :
             !ready ? "Selecteer een online sticks3_cal-sensor voor de test." :
             "Test gereed. De Tab5 logt automatisch. Voor 100 Hz: houd B op elke stick 2 s vast tot REC.");
    }
}
}  // namespace oartestui
