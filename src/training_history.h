#pragma once

#include <stddef.h>
#include <stdint.h>

#include "training.h"

// The history of finished trainings. Each training's results are one more file of its
// recording on the SD card, S<number>_<name>_training.csv beside the strokes, laps and info
// files, so they are named, renamed, listed and deleted together with the session. The text
// holds every effort's result. Plain C++ over a small file interface, so the host tests run it
// against memory and the device runs it against the SD card (training_history_device.cpp).
namespace training_history {

struct Summary {
    char name[training::NAME_LEN] = "";
    int32_t session = -1;  // number of the recording that holds the raw data
    int64_t when = 0;      // UTC seconds at arming; 0 when the clock was not set
    training::Outcome outcome = training::Outcome::None;
    uint16_t efforts = 0;
    uint16_t scored = 0;
    float seconds = 0;
    float workMetres = 0;
    uint32_t workStrokes = 0;
};

struct Effort {
    training::EffortResult result;
    char name[training::NAME_LEN] = "";
};

// One training's results; about 30 kB, so it lives in static storage and is shared.
struct Record {
    Summary head;
    training::Totals totals;
    int count = 0;
    Effort efforts[training::MAX_EFFORTS];
};

class File {
public:
    virtual ~File() = default;
    virtual bool readLine(char* out, size_t cap) = 0;  // without the newline; false at the end
    virtual bool write(const char* text) = 0;
};

enum class Mode : uint8_t { Read, Write, Append };

class Fs {
public:
    virtual ~Fs() = default;
    // The results file of the recording with this number. The caller deletes the File; null when
    // it cannot be opened (no such recording, or none for reading).
    virtual File* open(int session, Mode mode) = 0;
    virtual bool remove(int session) = 0;
    // Numbers of the recordings that have a results file, newest first; how many were written.
    virtual int sessions(int* out, int cap) = 0;
};

void setFs(Fs* fs);

// Writes the results of a finished controller beside its recording. False when nothing was
// kept (no storage, or a write failed; a half-written file is removed).
bool save(const training::Controller& ctl, const char* programName, int session, int64_t when);

// The summaries, newest first. Returns how many were written to out.
int list(Summary* out, int cap);

// Reads one training. Null when the file is missing or damaged. The record is reused by the
// next load.
const Record* load(int session);

// Removes the results of one training; its recording stays.
bool erase(int session);

// For the tests: the text format of one effort line and its reading back.
void effortLine(char* out, size_t cap, int index, const Effort& e);
bool parseEffort(const char* line, int& index, Effort& e);

}  // namespace training_history

namespace training_history {
// Device only (training_history_device.cpp): keeps the results on the SD card, in the session
// files in /rowing. Call once at start-up.
void useSd();
}  // namespace training_history
