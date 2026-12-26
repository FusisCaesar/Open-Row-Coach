// Host test for saved exercises and programs, against an in-memory NVS with failure injection.
//   g++ -std=c++17 -Wall -Wextra -Itests/stubs -Isrc tests/training_store.cpp src/training_store.cpp -o /tmp/training_store
//   /tmp/training_store
#include <Preferences.h>
#include <stdlib.h>

#include <vector>

#include "../src/nvs_backup.h"
#include "../src/training_presets.h"
#include "../src/training_store.h"
#include "check.h"

using namespace training;
using namespace training_store;

static int g_dirty = 0;
namespace nvs_backup {
void markDirty() { g_dirty++; }
}  // namespace nvs_backup

static void fresh() {
    FakeNvs::reset();
    g_dirty = 0;
    begin();
}

static Exercise named(const char* name, LengthType t, uint32_t len) {
    Exercise e;
    setName(e.name, name);
    e.type = t;
    e.length = len;
    e.primary = {Metric::Rate, 200, 240};
    return e;
}

static Program named(const char* name) {
    Program p = presets::program(1);
    setName(p.name, name);
    return p;
}

static std::vector<uint8_t> raw(const char* key) {
    auto& m = FakeNvs::store()["training"];
    return m.count(key) ? m[key].data : std::vector<uint8_t>{};
}

static void emptyStart() {
    fresh();
    CHECK(libraryCount() == 0 && programCount() == 0);
    CHECK(libraryAt(0) == nullptr && programAt(0) == nullptr && libraryAt(-1) == nullptr);
    Usage u = usage();
    CHECK(!u.locked && u.damaged == 0 && u.bytes > 0 && u.freeEntries == FakeNvs::capacity());
}

static void libraryRoundTrip() {
    fresh();
    Err why = Err::Ok;
    CHECK(saveExercise(presets::exercise(0)) == Result::Ok);
    CHECK(saveExercise(presets::exercise(1)) == Result::Ok);
    CHECK(saveExercise(presets::exercise(2)) == Result::Ok);  // metres, strokes and time
    CHECK(libraryCount() == 3 && g_dirty == 3);
    CHECK(raw("ver").size() == 1 && raw("ver")[0] == STORE_VERSION);

    Exercise custom = named("Pick drill", LengthType::Seconds, 90);
    custom.primary = {Metric::HeartRate, 140, 160};
    custom.secondary = {Metric::MetresPerStroke, 85, 95};
    CHECK(saveExercise(custom) == Result::Ok);

    begin();  // reload from the stored blobs
    CHECK(libraryCount() == 4);
    for (int i = 0; i < 3; i++) {
        const Exercise* e = libraryAt(i);
        Exercise want = presets::exercise(i);
        CHECK(e && strcmp(e->name, want.name) == 0 && e->type == want.type && e->length == want.length);
        CHECK(e && e->primary.metric == want.primary.metric && e->primary.lo == want.primary.lo);
        CHECK(e && e->secondary.metric == want.secondary.metric && e->secondary.hi == want.secondary.hi);
    }
    const Exercise* c = libraryAt(3);
    CHECK(c && c->primary.metric == Metric::HeartRate && c->secondary.metric == Metric::MetresPerStroke);
    CHECK(findExercise("PICK DRILL") == 3 && findExercise("none") == -1 && findExercise(nullptr) == -1);

    // Validation, names, replace, delete.
    Exercise bad = custom;
    setName(bad.name, "bad");
    bad.length = 0;
    CHECK(saveExercise(bad, -1, &why) == Result::Invalid && why == Err::BadLength);
    CHECK(saveExercise(named("pick drill", LengthType::Metres, 100)) == Result::Duplicate);
    CHECK(saveExercise(custom, 9) == Result::NotFound);
    Exercise longer = custom;
    longer.length = 120;
    CHECK(saveExercise(longer, 3) == Result::Ok);  // replacing itself is not a duplicate
    CHECK(libraryAt(3)->length == 120 && libraryCount() == 4);
    CHECK(saveExercise(longer, 0) == Result::Duplicate);  // would take another item's name
    CHECK(deleteExercise(1) == Result::Ok && libraryCount() == 3);
    CHECK(strcmp(libraryAt(1)->name, "5 min steady") == 0);
    CHECK(deleteExercise(3) == Result::NotFound);
    begin();
    CHECK(libraryCount() == 3 && findExercise("20 strokes rate") == -1);

    for (int i = libraryCount(); i < MAX_LIBRARY; i++) {
        char n[16];
        snprintf(n, sizeof(n), "ex %d", i);
        CHECK(saveExercise(named(n, LengthType::Metres, 100 + i)) == Result::Ok);
    }
    CHECK(libraryCount() == MAX_LIBRARY);
    CHECK(saveExercise(named("one more", LengthType::Metres, 1)) == Result::Full);
    CHECK(checkSaveExercise(named("one more", LengthType::Metres, 1)) == Result::Full);
}

static void programRoundTripAndCopies() {
    fresh();
    Exercise ex = presets::exercise(0);
    CHECK(saveExercise(ex) == Result::Ok);
    Program p = presets::program(0);
    CHECK(saveProgram(p) == Result::Ok);
    CHECK(saveProgram(named("Second")) == Result::Ok);
    CHECK(saveProgram(presets::program(2)) == Result::Ok);

    // A program keeps its own copy: editing or deleting the library item changes nothing.
    Exercise edited = ex;
    edited.length = 2000;
    CHECK(saveExercise(edited, 0) == Result::Ok);
    CHECK(deleteExercise(0) == Result::Ok);
    begin();
    CHECK(programCount() == 3 && libraryCount() == 0);
    const Program* a = programAt(0);
    CHECK(a && strcmp(a->name, "Mixed example") == 0 && a->steps[0].exercise.length == 500);
    CHECK(a && countEfforts(*a) == 11 && validateProgram(*a) == Err::Ok);
    CHECK(a && a->leadIn == 5 && a->groupCount == 1 && a->groups[0].repeats == 4);
    CHECK(a && a->steps[0].betweenRepeatsS == 90 && a->steps[0].afterS == 120);
    CHECK(strcmp(programAt(1)->name, "Second") == 0 && strcmp(programAt(2)->name, "4 x 5 min") == 0);
    CHECK(findProgram("second") == 1);

    // Saved form is normalized; an unplayable recovery is refused as-is but cleaned on save.
    Program messy = named("Messy");
    messy.steps[0].afterS = 30;
    Err why = Err::Ok;
    CHECK(checkArm(messy, &why) == Result::Ok);  // normalizing clears it, so it is playable
    CHECK(saveProgram(messy) == Result::Ok);
    CHECK(programAt(3)->steps[0].afterS == 0);

    Program invalid = named("Invalid");
    invalid.stepCount = 0;
    CHECK(saveProgram(invalid, -1, &why) == Result::Invalid && why == Err::NoSteps);
    CHECK(checkArm(invalid, &why) == Result::Invalid && why == Err::NoSteps);
    invalid = named("Bad lead");
    invalid.leadIn = 7;
    CHECK(saveProgram(invalid, -1, &why) == Result::Invalid && why == Err::BadLeadIn);
    CHECK(saveProgram(named("MIXED EXAMPLE")) == Result::Duplicate);

    // Replace keeps the position; delete then add appends.
    Program changed = named("Second");
    changed.leadIn = 10;
    CHECK(saveProgram(changed, 1) == Result::Ok && programAt(1)->leadIn == 10 && programCount() == 4);
    CHECK(deleteProgram(0) == Result::Ok && programCount() == 3);
    CHECK(saveProgram(named("Latest")) == Result::Ok);
    begin();
    CHECK(programCount() == 4);
    CHECK(strcmp(programAt(0)->name, "Second") == 0 && strcmp(programAt(3)->name, "Latest") == 0);
    CHECK(deleteProgram(4) == Result::NotFound && deleteProgram(-1) == Result::NotFound);
    CHECK(saveProgram(changed, 7) == Result::NotFound);

    for (int i = programCount(); i < MAX_PROGRAMS; i++) {
        char n[24];
        snprintf(n, sizeof(n), "prog %d", i);
        CHECK(saveProgram(named(n)) == Result::Ok);
    }
    CHECK(programCount() == MAX_PROGRAMS);
    CHECK(saveProgram(named("overflow")) == Result::Full);
    CHECK(checkSaveProgram(named("overflow")) == Result::Full);
    CHECK(saveProgram(named("prog 5"), 0) == Result::Duplicate);
}

static void failedWritesKeepData() {
    fresh();
    CHECK(saveExercise(presets::exercise(0)) == Result::Ok);
    CHECK(saveProgram(presets::program(0)) == Result::Ok);
    std::vector<uint8_t> libBefore = raw("lib"), progBefore = raw("p0");
    int dirty = g_dirty;

    FakeNvs::failWrites() = 1;
    Exercise longer = presets::exercise(0);
    longer.length = 800;
    CHECK(saveExercise(longer, 0) == Result::WriteFailed);
    CHECK(libraryAt(0)->length == 500 && raw("lib") == libBefore);

    FakeNvs::failWrites() = 1;
    Program changed = presets::program(0);
    changed.leadIn = 3;
    CHECK(saveProgram(changed, 0) == Result::WriteFailed);
    CHECK(programAt(0)->leadIn == 5 && raw("p0") == progBefore && programCount() == 1);

    FakeNvs::failWrites() = 1;
    CHECK(saveProgram(named("New")) == Result::WriteFailed);
    CHECK(programCount() == 1 && raw("p1").empty());

    FakeNvs::failWrites() = 1;
    CHECK(deleteProgram(0) == Result::WriteFailed && programCount() == 1 && raw("p0") == progBefore);
    FakeNvs::failWrites() = 1;
    CHECK(deleteExercise(0) == Result::WriteFailed && libraryCount() == 1 && raw("lib") == libBefore);

    FakeNvs::failOpen() = true;
    CHECK(saveProgram(named("New")) == Result::WriteFailed && programCount() == 1);
    CHECK(saveExercise(named("New", LengthType::Metres, 5)) == Result::WriteFailed && libraryCount() == 1);
    FakeNvs::failOpen() = false;
    CHECK(g_dirty == dirty);  // nothing changed, no backup requested

    FakeNvs::failWrites() = 0;
    begin();
    CHECK(libraryCount() == 1 && programCount() == 1 && libraryAt(0)->length == 500);
    CHECK(saveProgram(named("New")) == Result::Ok && programCount() == 2);

    // Storing the version key may fail without losing the item; it is retried next save.
    fresh();
    FakeNvs::failWrites() = -1;
    CHECK(saveProgram(named("X")) == Result::WriteFailed);
    FakeNvs::failWrites() = 0;
    CHECK(saveProgram(named("X")) == Result::Ok);
    CHECK(raw("ver").size() == 1);
}

static void capacity() {
    fresh();
    // Room for the item itself but not the reserve left for Wi-Fi and settings.
    FakeNvs::capacity() = RESERVED_ENTRIES + 2;
    int writes = FakeNvs::writes();
    CHECK(checkSaveProgram(named("a")) == Result::NoCapacity);
    CHECK(saveProgram(named("a")) == Result::NoCapacity);
    CHECK(saveExercise(presets::exercise(0)) == Result::NoCapacity);
    CHECK(programCount() == 0 && libraryCount() == 0 && FakeNvs::writes() == writes && raw("p0").empty());

    FakeNvs::capacity() = 630;
    CHECK(checkSaveProgram(named("a")) == Result::Ok);
    CHECK(checkSaveExercise(presets::exercise(0)) == Result::Ok);
    CHECK(FakeNvs::writes() == writes);  // a check writes nothing

    // Other data fills the partition: refuse before writing, and keep what is stored.
    CHECK(saveProgram(named("a")) == Result::Ok);
    std::vector<uint8_t> before = raw("p0");
    FakeNvs::capacity() = FakeNvs::used() + RESERVED_ENTRIES;
    CHECK(saveProgram(named("a"), 0) == Result::NoCapacity);
    CHECK(saveProgram(named("b")) == Result::NoCapacity && raw("p0") == before);
    // With room again, the same save works.
    FakeNvs::capacity() = 630;
    CHECK(usage().freeEntries > RESERVED_ENTRIES);

    // The largest possible library and programs fit a default-sized partition (about 24 KB).
    fresh();
    for (int i = 0; i < MAX_LIBRARY; i++) {
        char n[16];
        snprintf(n, sizeof(n), "max %d", i);
        CHECK(saveExercise(named(n, LengthType::Seconds, 60 + i)) == Result::Ok);
    }
    for (int i = 0; i < MAX_PROGRAMS; i++) {
        Program p;
        snprintf(p.name, sizeof(p.name), "max program %d", i);
        for (int s = 0; s < MAX_STEPS; s++) {
            Exercise e = presets::exercise(s % 3);
            snprintf(e.name, sizeof(e.name), "step %d name %d", s, i);
            insertStep(p, s, e);
            p.steps[s].repeats = 2;
            p.steps[s].betweenRepeatsS = 30;
            p.steps[s].afterS = 60;
        }
        for (int g = 0; g < MAX_GROUPS; g++) groupSteps(p, g * 3, 2, 2);
        normalizeProgram(p);
        CHECK(saveProgram(p) == Result::Ok);
    }
    Usage u = usage();
    CHECK(u.programs == MAX_PROGRAMS && u.exercises == MAX_LIBRARY);
    CHECK(u.bytes <= MAX_TOTAL_BYTES && u.bytes > 5000);
    CHECK(u.freeEntries > RESERVED_ENTRIES + 300);
    size_t usedByUs = FakeNvs::used();
    CHECK(usedByUs < 300);
    begin();
    CHECK(programCount() == MAX_PROGRAMS && libraryCount() == MAX_LIBRARY && usage().damaged == 0);
    for (auto& kv : FakeNvs::store()["training"]) CHECK(kv.second.data.size() <= 4096);
}

static void newerDataIsLeftAlone() {
    fresh();
    CHECK(saveProgram(presets::program(0)) == Result::Ok);
    CHECK(saveExercise(presets::exercise(0)) == Result::Ok);
    auto& m = FakeNvs::store()["training"];
    std::vector<uint8_t> p0 = m["p0"].data, lib = m["lib"].data;

    m["ver"].data[0] = STORE_VERSION + 1;
    begin();
    CHECK(usage().locked && programCount() == 0 && libraryCount() == 0);
    CHECK(saveProgram(named("a")) == Result::Locked && saveExercise(presets::exercise(1)) == Result::Locked);
    CHECK(deleteProgram(0) == Result::Locked && deleteExercise(0) == Result::Locked);
    CHECK(checkSaveProgram(named("a")) == Result::Locked);
    CHECK(raw("p0") == p0 && raw("lib") == lib);

    // A blob with a newer format byte (valid CRC) locks the store too.
    m["ver"].data[0] = STORE_VERSION;
    std::vector<uint8_t> newer = p0;
    newer[0] = BLOB_FORMAT + 1;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i + 4 < newer.size(); i++) {
        crc ^= newer[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    crc = ~crc;
    for (int i = 0; i < 4; i++) newer[newer.size() - 4 + i] = (uint8_t)(crc >> (8 * i));
    m["p0"].data = newer;
    begin();
    CHECK(usage().locked && saveProgram(named("a")) == Result::Locked && raw("p0") == newer);
    CHECK(programCount() == 0 && libraryCount() == 0);

    m["p0"].data = p0;
    begin();
    CHECK(!usage().locked && programCount() == 1 && libraryCount() == 1);
    // Missing version key (an interrupted first save) is still readable.
    m.erase("ver");
    begin();
    CHECK(programCount() == 1);
}

static void damagedBlobsAreSkipped() {
    fresh();
    CHECK(saveProgram(named("one")) == Result::Ok);
    CHECK(saveProgram(named("two")) == Result::Ok);
    CHECK(saveProgram(named("three")) == Result::Ok);
    CHECK(saveExercise(presets::exercise(0)) == Result::Ok);
    auto& m = FakeNvs::store()["training"];
    m["p1"].data[10] ^= 0x55;  // bit rot in the middle
    m["lib"].data.pop_back();  // truncated
    begin();
    Usage u = usage();
    CHECK(u.damaged == 2 && !u.locked);
    CHECK(programCount() == 2 && strcmp(programAt(0)->name, "one") == 0 && strcmp(programAt(1)->name, "three") == 0);
    CHECK(libraryCount() == 0);
    // The freed slot is reused and the survivors are untouched.
    CHECK(saveProgram(named("four")) == Result::Ok);
    CHECK(programCount() == 3 && strcmp(programAt(2)->name, "four") == 0);
    begin();
    CHECK(usage().damaged == 1);  // the truncated library blob is still stored
    CHECK(programCount() == 3);
    CHECK(saveExercise(presets::exercise(1)) == Result::Ok);  // saving rewrites a good library
    begin();
    CHECK(usage().damaged == 0 && libraryCount() == 1);

    // Oversized blob and wrong format byte.
    m["p5"].blob = m["p6"].blob = true;
    m["p5"].data.assign(5000, 1);
    m["p6"].data.assign(40, 0);
    begin();
    CHECK(usage().damaged == 2 && programCount() == 3);

    // A stored program that no longer validates is not loaded.
    fresh();
    Program bad = presets::program(0);
    bad.steps[0].afterS = 0;
    bad.steps[2].afterS = 99;  // after the final effort
    uint8_t buf[MAX_PROGRAM_BYTES];
    size_t len = 0;
    CHECK(encodeProgram(bad, 1, buf, sizeof(buf), len));
    Program out;
    uint32_t seq = 0;
    CHECK(!decodeProgram(buf, len, out, seq));
    CHECK(encodeProgram(presets::program(0), 7, buf, sizeof(buf), len));
    CHECK(decodeProgram(buf, len, out, seq) && seq == 7 && countEfforts(out) == 11);
    CHECK(!decodeProgram(buf, len - 1, out, seq) && !decodeProgram(buf, len + 1, out, seq) && !decodeProgram(buf, 3, out, seq));
    CHECK(!decodeProgram(nullptr, 0, out, seq));
    CHECK(!encodeProgram(presets::program(0), 1, buf, 20, len));
}

static void sizes() {
    CHECK(MAX_PROGRAM_BYTES == 1 + 4 + 24 + 3 + 12 * 45 + 4 * 5 + 4);
    CHECK(MAX_LIBRARY_BYTES == 2 + 16 * 39 + 4);
    uint8_t buf[MAX_PROGRAM_BYTES];
    size_t len = 0;
    CHECK(encodeProgram(presets::program(0), 1, buf, sizeof(buf), len) && len == 1 + 4 + 24 + 3 + 3 * 45 + 5 + 4);
    Exercise items[2] = {presets::exercise(0), presets::exercise(1)};
    uint8_t lb[MAX_LIBRARY_BYTES];
    CHECK(encodeLibrary(items, 2, lb, sizeof(lb), len) && len == 2 + 2 * 39 + 4);
    Exercise back[MAX_LIBRARY];
    int n = 0;
    CHECK(decodeLibrary(lb, len, back, n) && n == 2 && back[1].length == 20);
    items[1] = items[0];  // duplicate names are not a valid library
    CHECK(encodeLibrary(items, 2, lb, sizeof(lb), len) && !decodeLibrary(lb, len, back, n));
    CHECK(!encodeLibrary(items, MAX_LIBRARY + 1, lb, sizeof(lb), len));
}

int main() {
    emptyStart();
    libraryRoundTrip();
    programRoundTripAndCopies();
    failedWritesKeepData();
    capacity();
    newerDataIsLeftAlone();
    damagedBlobsAreSkipped();
    sizes();
    return TEST_DONE();
}
