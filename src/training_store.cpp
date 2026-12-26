#include "training_store.h"

#include <Preferences.h>
#include <string.h>

#include <new>

#include "nvs_backup.h"

using training::Err;
using training::Exercise;
using training::Program;

namespace training_store {

namespace {

constexpr const char* NS = "training";

struct Saved {
    Program prog;
    uint8_t slot = 0;
    uint32_t seq = 0;
};

Exercise lib[training::MAX_LIBRARY];
int libN = 0;
Saved progs[training::MAX_PROGRAMS];
int progN = 0;
uint32_t nextSeq = 1;
bool locked = false;
int damaged = 0;
bool verStored = false;

uint32_t crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return ~crc;
}

struct Writer {
    uint8_t* buf;
    size_t cap;
    size_t len = 0;
    bool ok = true;
    void u8(uint8_t v) {
        if (len < cap) buf[len++] = v;
        else ok = false;
    }
    void u16(uint16_t v) {
        u8((uint8_t)v);
        u8((uint8_t)(v >> 8));
    }
    void u32(uint32_t v) {
        u16((uint16_t)v);
        u16((uint16_t)(v >> 16));
    }
    void name(const char* s) {
        size_t n = strnlen(s, training::NAME_LEN - 1);
        for (int i = 0; i < training::NAME_LEN; i++) u8(i < (int)n ? (uint8_t)s[i] : 0);
    }
    void goal(const training::Goal& g) {
        u8((uint8_t)g.metric);
        u16((uint16_t)g.lo);
        u16((uint16_t)g.hi);
    }
    void exercise(const Exercise& e) {
        name(e.name);
        u8((uint8_t)e.type);
        u32(e.length);
        goal(e.primary);
        goal(e.secondary);
    }
    void crc() { u32(crc32(buf, len)); }
};

struct Reader {
    const uint8_t* buf;
    size_t len;
    size_t pos = 0;
    bool ok = true;
    uint8_t u8() {
        if (pos >= len) {
            ok = false;
            return 0;
        }
        return buf[pos++];
    }
    uint16_t u16() {
        uint16_t lo = u8();
        return (uint16_t)(lo | (u8() << 8));
    }
    uint32_t u32() {
        uint32_t lo = u16();
        return lo | ((uint32_t)u16() << 16);
    }
    void name(char* dst) {
        for (int i = 0; i < training::NAME_LEN; i++) dst[i] = (char)u8();
        dst[training::NAME_LEN - 1] = 0;
    }
    void goal(training::Goal& g) {
        g.metric = (training::Metric)u8();
        g.lo = (int16_t)u16();
        g.hi = (int16_t)u16();
    }
    void exercise(Exercise& e) {
        name(e.name);
        e.type = (training::LengthType)u8();
        e.length = u32();
        goal(e.primary);
        goal(e.secondary);
    }
};

// Checks the trailing CRC32 and leaves r just after the format byte. A blob from a newer
// format is reported through newer without being read further.
bool openBlob(const uint8_t* in, size_t len, Reader& r, bool* newer) {
    if (newer) *newer = false;
    if (!in || len < 1 + 4) return false;
    if (in[0] > BLOB_FORMAT) {
        if (newer) *newer = true;
        return false;
    }
    if (in[0] != BLOB_FORMAT) return false;
    uint32_t stored = (uint32_t)in[len - 4] | ((uint32_t)in[len - 3] << 8) | ((uint32_t)in[len - 2] << 16) |
                      ((uint32_t)in[len - 1] << 24);
    if (crc32(in, len - 4) != stored) return false;
    r.buf = in;
    r.len = len - 4;
    r.pos = 1;
    r.ok = true;
    return true;
}

bool sameName(const char* a, const char* b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        if (!x) return true;
    }
}

void slotKey(int slot, char* key) {
    key[0] = 'p';
    key[1] = (char)('0' + slot);
    key[2] = 0;
}

// Entries one blob needs: its index, one data header and 32 bytes of data each, plus one spare.
size_t entriesFor(size_t bytes) { return 3 + (bytes + 31) / 32; }

size_t savedBytes() {
    size_t total = 0;
    uint8_t buf[MAX_LIBRARY_BYTES];
    size_t len = 0;
    if (encodeLibrary(lib, libN, buf, sizeof(buf), len)) total += len;
    for (int i = 0; i < progN; i++) {
        uint8_t pb[MAX_PROGRAM_BYTES];
        if (encodeProgram(progs[i].prog, progs[i].seq, pb, sizeof(pb), len)) total += len;
    }
    return total;
}

// A blob replaces its old copy only after the new one is written, so both exist at once.
Result capacityFor(Preferences& prefs, size_t bytes) {
    size_t freeNow = prefs.freeEntries();
    if (freeNow < entriesFor(bytes) + RESERVED_ENTRIES) return Result::NoCapacity;
    return Result::Ok;
}

bool writeBlob(Preferences& prefs, const char* key, const uint8_t* data, size_t len) {
    if (prefs.putBytes(key, data, len) != len) return false;
    if (prefs.getBytesLength(key) != len) return false;
    if (!verStored) verStored = prefs.putUChar("ver", STORE_VERSION) == sizeof(uint8_t);
    return true;
}

int libraryIndexOfName(const char* name, int skip) {
    for (int i = 0; i < libN; i++)
        if (i != skip && sameName(lib[i].name, name)) return i;
    return -1;
}

int programIndexOfName(const char* name, int skip) {
    for (int i = 0; i < progN; i++)
        if (i != skip && sameName(progs[i].prog.name, name)) return i;
    return -1;
}

void setWhy(Err* why, Err e) {
    if (why) *why = e;
}

struct ExercisePlan {
    Exercise item;
    int index = -1;  // slot in lib the item goes to
    uint8_t blob[MAX_LIBRARY_BYTES];
    size_t len = 0;
};

Result planExercise(const Exercise& e, int replaceIndex, Err* why, ExercisePlan& plan) {
    setWhy(why, Err::Ok);
    if (locked) return Result::Locked;
    if (replaceIndex < -1 || replaceIndex >= libN) return Result::NotFound;
    plan.item = e;
    if (plan.item.secondary.metric == training::Metric::None) plan.item.secondary = training::Goal{};
    Err err = training::validateExercise(plan.item);
    if (err != Err::Ok) {
        setWhy(why, err);
        return Result::Invalid;
    }
    if (libraryIndexOfName(plan.item.name, replaceIndex) >= 0) return Result::Duplicate;
    if (replaceIndex < 0 && libN >= training::MAX_LIBRARY) return Result::Full;
    plan.index = replaceIndex < 0 ? libN : replaceIndex;
    Exercise next[training::MAX_LIBRARY];
    int n = libN;
    for (int i = 0; i < libN; i++) next[i] = lib[i];
    next[plan.index] = plan.item;
    if (replaceIndex < 0) n++;
    if (!encodeLibrary(next, n, plan.blob, sizeof(plan.blob), plan.len)) return Result::Invalid;
    Preferences prefs;
    if (!prefs.begin(NS, false)) return Result::WriteFailed;
    Result cap = capacityFor(prefs, plan.len);
    prefs.end();
    return cap;
}

struct ProgramPlan {
    Program item;
    int index = -1;  // position in progs
    uint8_t slot = 0;
    uint32_t seq = 0;
    uint8_t blob[MAX_PROGRAM_BYTES];
    size_t len = 0;
};

Result planProgram(const Program& p, int replaceIndex, Err* why, ProgramPlan& plan) {
    setWhy(why, Err::Ok);
    if (locked) return Result::Locked;
    if (replaceIndex < -1 || replaceIndex >= progN) return Result::NotFound;
    plan.item = p;
    training::normalizeProgram(plan.item);
    Err err = training::validateProgram(plan.item);
    if (err != Err::Ok) {
        setWhy(why, err);
        return Result::Invalid;
    }
    if (programIndexOfName(plan.item.name, replaceIndex) >= 0) return Result::Duplicate;
    if (replaceIndex >= 0) {
        plan.index = replaceIndex;
        plan.slot = progs[replaceIndex].slot;
        plan.seq = progs[replaceIndex].seq;
    } else {
        if (progN >= training::MAX_PROGRAMS) return Result::Full;
        bool used[training::MAX_PROGRAMS] = {};
        for (int i = 0; i < progN; i++) used[progs[i].slot] = true;
        int slot = 0;
        while (slot < training::MAX_PROGRAMS && used[slot]) slot++;
        if (slot >= training::MAX_PROGRAMS) return Result::Full;
        plan.index = progN;
        plan.slot = (uint8_t)slot;
        plan.seq = nextSeq;
    }
    if (!encodeProgram(plan.item, plan.seq, plan.blob, sizeof(plan.blob), plan.len)) return Result::Invalid;
    Preferences prefs;
    if (!prefs.begin(NS, false)) return Result::WriteFailed;
    Result cap = capacityFor(prefs, plan.len);
    prefs.end();
    return cap;
}

}  // namespace

bool encodeLibrary(const Exercise* items, int count, uint8_t* out, size_t cap, size_t& len) {
    len = 0;
    if (count < 0 || count > training::MAX_LIBRARY) return false;
    Writer w{out, cap};
    w.u8(BLOB_FORMAT);
    w.u8((uint8_t)count);
    for (int i = 0; i < count; i++) w.exercise(items[i]);
    w.crc();
    len = w.len;
    return w.ok;
}

bool decodeLibrary(const uint8_t* in, size_t len, Exercise* items, int& count, bool* newer) {
    count = 0;
    Reader r{};
    if (!openBlob(in, len, r, newer)) return false;
    int n = r.u8();
    if (n > training::MAX_LIBRARY) return false;
    Exercise tmp[training::MAX_LIBRARY];
    for (int i = 0; i < n; i++) {
        r.exercise(tmp[i]);
        if (!r.ok || training::validateExercise(tmp[i]) != Err::Ok) return false;
        for (int j = 0; j < i; j++)
            if (sameName(tmp[j].name, tmp[i].name)) return false;
    }
    if (!r.ok || r.pos != r.len) return false;
    for (int i = 0; i < n; i++) items[i] = tmp[i];
    count = n;
    return true;
}

bool encodeProgram(const Program& p, uint32_t seq, uint8_t* out, size_t cap, size_t& len) {
    len = 0;
    if (p.stepCount > training::MAX_STEPS || p.groupCount > training::MAX_GROUPS) return false;
    Writer w{out, cap};
    w.u8(BLOB_FORMAT);
    w.u32(seq);
    w.name(p.name);
    w.u8(p.leadIn);
    w.u8(p.stepCount);
    w.u8(p.groupCount);
    for (int i = 0; i < p.stepCount; i++) {
        const training::Step& s = p.steps[i];
        w.exercise(s.exercise);
        w.u8(s.repeats);
        w.u16(s.betweenRepeatsS);
        w.u16(s.afterS);
        w.u8(s.group);
    }
    for (int g = 0; g < p.groupCount; g++) {
        w.u8(p.groups[g].repeats);
        w.u16(p.groups[g].betweenRepeatsS);
        w.u16(p.groups[g].afterS);
    }
    w.crc();
    len = w.len;
    return w.ok;
}

bool decodeProgram(const uint8_t* in, size_t len, Program& p, uint32_t& seq, bool* newer) {
    Reader r{};
    if (!openBlob(in, len, r, newer)) return false;
    Program tmp;
    uint32_t s = r.u32();
    r.name(tmp.name);
    tmp.leadIn = r.u8();
    tmp.stepCount = r.u8();
    tmp.groupCount = r.u8();
    if (!r.ok || tmp.stepCount > training::MAX_STEPS || tmp.groupCount > training::MAX_GROUPS) return false;
    for (int i = 0; i < tmp.stepCount; i++) {
        training::Step& st = tmp.steps[i];
        r.exercise(st.exercise);
        st.repeats = r.u8();
        st.betweenRepeatsS = r.u16();
        st.afterS = r.u16();
        st.group = r.u8();
    }
    for (int g = 0; g < tmp.groupCount; g++) {
        tmp.groups[g].repeats = r.u8();
        tmp.groups[g].betweenRepeatsS = r.u16();
        tmp.groups[g].afterS = r.u16();
    }
    if (!r.ok || r.pos != r.len || training::validateProgram(tmp) != Err::Ok) return false;
    p = tmp;
    seq = s;
    return true;
}

void begin() {
    libN = 0;
    progN = 0;
    nextSeq = 1;
    locked = false;
    damaged = 0;
    verStored = false;
    for (int i = 0; i < training::MAX_LIBRARY; i++) lib[i] = Exercise{};
    for (int i = 0; i < training::MAX_PROGRAMS; i++) progs[i] = Saved{};

    Preferences prefs;
    if (!prefs.begin(NS, false)) return;
    uint8_t ver = prefs.getUChar("ver", 0);
    verStored = ver != 0;
    if (ver > STORE_VERSION) {
        locked = true;
        prefs.end();
        return;
    }

    size_t len = prefs.getBytesLength("lib");
    if (len) {
        uint8_t buf[MAX_LIBRARY_BYTES];
        bool newer = false;
        int n = 0;
        if (len <= sizeof(buf) && prefs.getBytes("lib", buf, len) == len && decodeLibrary(buf, len, lib, n, &newer)) {
            libN = n;
        } else if (newer) {
            locked = true;
        } else {
            damaged++;
        }
    }

    for (int slot = 0; slot < training::MAX_PROGRAMS && !locked; slot++) {
        char key[3];
        slotKey(slot, key);
        len = prefs.getBytesLength(key);
        if (!len) continue;
        uint8_t buf[MAX_PROGRAM_BYTES];
        Saved s;
        bool newer = false;
        if (len > sizeof(buf) || prefs.getBytes(key, buf, len) != len ||
            !decodeProgram(buf, len, s.prog, s.seq, &newer)) {
            if (newer) locked = true;
            else damaged++;
            continue;
        }
        bool dup = false;
        for (int i = 0; i < progN; i++)
            if (sameName(progs[i].prog.name, s.prog.name)) dup = true;
        if (dup) {
            damaged++;
            continue;
        }
        s.slot = (uint8_t)slot;
        int at = progN++;
        while (at > 0 && progs[at - 1].seq > s.seq) {
            progs[at] = progs[at - 1];
            at--;
        }
        progs[at] = s;
        if (s.seq >= nextSeq) nextSeq = s.seq + 1;
    }
    prefs.end();

    if (locked) {
        libN = 0;
        progN = 0;
    }
}

int libraryCount() { return libN; }

const Exercise* libraryAt(int index) { return (index >= 0 && index < libN) ? &lib[index] : nullptr; }

int findExercise(const char* name) { return name ? libraryIndexOfName(name, -1) : -1; }

Result checkSaveExercise(const Exercise& e, int replaceIndex, Err* why) {
    ExercisePlan* plan = new (std::nothrow) ExercisePlan();
    if (!plan) return Result::WriteFailed;
    Result r = planExercise(e, replaceIndex, why, *plan);
    delete plan;
    return r;
}

Result saveExercise(const Exercise& e, int replaceIndex, Err* why) {
    ExercisePlan* plan = new (std::nothrow) ExercisePlan();
    if (!plan) return Result::WriteFailed;
    Result r = planExercise(e, replaceIndex, why, *plan);
    if (r == Result::Ok) {
        Preferences prefs;
        if (!prefs.begin(NS, false) || !writeBlob(prefs, "lib", plan->blob, plan->len)) {
            r = Result::WriteFailed;
        } else {
            lib[plan->index] = plan->item;
            if (replaceIndex < 0) libN++;
        }
        prefs.end();
        if (r == Result::Ok) nvs_backup::markDirty();
    }
    delete plan;
    return r;
}

Result deleteExercise(int index) {
    if (locked) return Result::Locked;
    if (index < 0 || index >= libN) return Result::NotFound;
    Exercise next[training::MAX_LIBRARY];
    int n = 0;
    for (int i = 0; i < libN; i++)
        if (i != index) next[n++] = lib[i];
    uint8_t blob[MAX_LIBRARY_BYTES];
    size_t len = 0;
    if (!encodeLibrary(next, n, blob, sizeof(blob), len)) return Result::Invalid;
    Preferences prefs;
    if (!prefs.begin(NS, false)) return Result::WriteFailed;
    bool ok = writeBlob(prefs, "lib", blob, len);
    prefs.end();
    if (!ok) return Result::WriteFailed;
    for (int i = 0; i < n; i++) lib[i] = next[i];
    lib[n] = Exercise{};
    libN = n;
    nvs_backup::markDirty();
    return Result::Ok;
}

int programCount() { return progN; }

const Program* programAt(int index) { return (index >= 0 && index < progN) ? &progs[index].prog : nullptr; }

int findProgram(const char* name) { return name ? programIndexOfName(name, -1) : -1; }

Result checkArm(const Program& p, Err* why) {
    Program copy = p;
    training::normalizeProgram(copy);
    Err err = training::validateProgram(copy);
    setWhy(why, err);
    return err == Err::Ok ? Result::Ok : Result::Invalid;
}

Result checkSaveProgram(const Program& p, int replaceIndex, Err* why) {
    ProgramPlan* plan = new (std::nothrow) ProgramPlan();
    if (!plan) return Result::WriteFailed;
    Result r = planProgram(p, replaceIndex, why, *plan);
    delete plan;
    return r;
}

Result saveProgram(const Program& p, int replaceIndex, Err* why) {
    ProgramPlan* plan = new (std::nothrow) ProgramPlan();
    if (!plan) return Result::WriteFailed;
    Result r = planProgram(p, replaceIndex, why, *plan);
    if (r == Result::Ok) {
        char key[3];
        slotKey(plan->slot, key);
        Preferences prefs;
        if (!prefs.begin(NS, false) || !writeBlob(prefs, key, plan->blob, plan->len)) {
            r = Result::WriteFailed;
        } else {
            Saved& s = progs[plan->index];
            s.prog = plan->item;
            s.slot = plan->slot;
            s.seq = plan->seq;
            if (replaceIndex < 0) {
                progN++;
                nextSeq++;
            }
        }
        prefs.end();
        if (r == Result::Ok) nvs_backup::markDirty();
    }
    delete plan;
    return r;
}

Result deleteProgram(int index) {
    if (locked) return Result::Locked;
    if (index < 0 || index >= progN) return Result::NotFound;
    char key[3];
    slotKey(progs[index].slot, key);
    Preferences prefs;
    if (!prefs.begin(NS, false)) return Result::WriteFailed;
    bool ok = !prefs.isKey(key) || prefs.remove(key);
    prefs.end();
    if (!ok) return Result::WriteFailed;
    for (int i = index; i < progN - 1; i++) progs[i] = progs[i + 1];
    progs[progN - 1] = Saved{};
    progN--;
    nvs_backup::markDirty();
    return Result::Ok;
}

Usage usage() {
    Usage u;
    u.exercises = libN;
    u.programs = progN;
    u.bytes = savedBytes();
    u.locked = locked;
    u.damaged = damaged;
    Preferences prefs;
    if (prefs.begin(NS, false)) {
        u.freeEntries = prefs.freeEntries();
        prefs.end();
    }
    return u;
}

}  // namespace training_store
