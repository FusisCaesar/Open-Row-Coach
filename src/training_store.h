#pragma once

#include <stddef.h>
#include <stdint.h>

#include "training_types.h"

// Saved exercises (the library) and saved programs, kept in the "training" NVS namespace and
// mirrored to the SD card by nvs_backup. Everything is bounded: MAX_LIBRARY exercises and
// MAX_PROGRAMS programs, a few KB in all, held in static memory.
//
// Layout (ver 1): "ver" u8; "lib" one blob with every library exercise; "p0".."p7" one blob per
// program slot. Each blob starts with a format byte and ends with a CRC32, so a damaged blob is
// skipped on load without hiding the others. A save builds and checks the new blob first, writes
// only that one key and only then changes the in-memory copy: when a write fails, the earlier
// version of that item is still stored and still shown. Programs keep a COPY of every exercise
// they use, so nothing here ties a program to a library entry.
//
// Data written by a newer firmware (ver or a blob format above ours) is left untouched: the
// store comes up empty and locked, and every save is refused until the firmware is updated.
namespace training_store {

constexpr uint8_t STORE_VERSION = 1;
constexpr uint8_t BLOB_FORMAT = 1;

// Largest encoded blobs. Both stay far below the 4096-byte limit of one nvs_backup entry.
constexpr size_t EXERCISE_BYTES = training::NAME_LEN + 1 + 4 + 5 + 5;
constexpr size_t STEP_BYTES = EXERCISE_BYTES + 1 + 2 + 2 + 1;
constexpr size_t GROUP_BYTES = 5;
constexpr size_t MAX_PROGRAM_BYTES =
    1 + 4 + training::NAME_LEN + 3 + training::MAX_STEPS * STEP_BYTES + training::MAX_GROUPS * GROUP_BYTES + 4;
constexpr size_t MAX_LIBRARY_BYTES = 2 + training::MAX_LIBRARY * EXERCISE_BYTES + 4;
constexpr size_t MAX_TOTAL_BYTES = MAX_LIBRARY_BYTES + training::MAX_PROGRAMS * MAX_PROGRAM_BYTES;
static_assert(MAX_PROGRAM_BYTES <= 4096 && MAX_LIBRARY_BYTES <= 4096, "one blob must fit a backup entry");

// NVS entries kept free for other namespaces (Wi-Fi, accounts, settings); saving that would eat
// into this reserve is refused.
constexpr size_t RESERVED_ENTRIES = 40;

enum class Result : uint8_t {
    Ok = 0,
    Invalid,      // the item fails validation; the reason is in the optional training::Err
    Duplicate,    // another item already has this name
    Full,         // MAX_LIBRARY or MAX_PROGRAMS reached
    NoCapacity,   // flash has too few free entries; nothing was written
    WriteFailed,  // flash write failed; the stored data is unchanged
    Locked,       // data from a newer firmware is present; saves are refused
    NotFound,     // index out of range
};

// Loads everything. Call after nvs_backup::begin(). Safe to call again.
void begin();

// ---- Library ----
int libraryCount();
const training::Exercise* libraryAt(int index);
int findExercise(const char* name);  // -1 when absent; names compare without regard to ASCII case

// Adds an exercise, or replaces the one at replaceIndex (-1 = add). Programs already made from
// the old version keep their own copy.
Result saveExercise(const training::Exercise& e, int replaceIndex = -1, training::Err* why = nullptr);
Result deleteExercise(int index);

// ---- Programs ----
int programCount();
const training::Program* programAt(int index);  // in the order they were first saved
int findProgram(const char* name);

// Normalizes and validates the program, then saves it as a new one or over replaceIndex.
Result saveProgram(const training::Program& p, int replaceIndex = -1, training::Err* why = nullptr);
Result deleteProgram(int index);

// Whether a program can be started: valid structure and settings, within the effort limit. Arming
// writes nothing, so no flash capacity is involved.
Result checkArm(const training::Program& p, training::Err* why = nullptr);

// Whether saving would succeed right now, without writing anything.
Result checkSaveExercise(const training::Exercise& e, int replaceIndex = -1, training::Err* why = nullptr);
Result checkSaveProgram(const training::Program& p, int replaceIndex = -1, training::Err* why = nullptr);

struct Usage {
    int exercises = 0;
    int programs = 0;
    size_t bytes = 0;         // encoded size of everything saved
    size_t freeEntries = 0;   // free NVS entries, 0 when the store is unavailable
    bool locked = false;      // newer data present, saves refused
    int damaged = 0;          // blobs that failed their checks on the last load
};
Usage usage();

// ---- Encoding, exposed for tests ----
bool encodeProgram(const training::Program& p, uint32_t seq, uint8_t* out, size_t cap, size_t& len);
// Validates what it reads; fails on a short, long, damaged or invalid blob. newer is set when the
// blob was written by a newer format.
bool decodeProgram(const uint8_t* in, size_t len, training::Program& p, uint32_t& seq, bool* newer = nullptr);
bool encodeLibrary(const training::Exercise* items, int count, uint8_t* out, size_t cap, size_t& len);
bool decodeLibrary(const uint8_t* in, size_t len, training::Exercise* items, int& count, bool* newer = nullptr);

}  // namespace training_store
