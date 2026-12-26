#pragma once

#include <stddef.h>
#include <stdint.h>

// The session recordings in /rowing on the SD card. A session's files are
// S####_<stream>.csv, or S####_<label>_<stream>.csv once it has been given a name;
// spaces in the label are stored as '_'.
namespace recordings {

constexpr int MAX_LABEL = 24;
constexpr int MAX_SESSIONS = 400;

struct Info {
    int number;
    char label[MAX_LABEL + 1];  // as shown, with spaces; empty if never named
    char start[20];             // "2026-10-18 21:30" (local time) or empty if unknown
    float durationS;            // 0 if unknown
    uint32_t bytes;             // all files of the session
    uint32_t startUtc;          // from info.csv, for comparison with the analysis app
    bool hasImu;
    bool ambiguous;            // mixed labels or unexpected files: no bulk actions
    bool hasDiagnostics;       // even a short static measurement may be intentional

    constexpr bool shortSession() const { return !ambiguous && !hasDiagnostics && durationS > 0 && durationS < 30; }
    constexpr bool uploadable() const { return !ambiguous && hasImu; }
};

// Re-reads the card. Newest session first.
void scan();
int count();
bool get(int i, Info& out);
// Full path of one of a scanned session's files, e.g. stream "seconds".
bool pathOf(int number, const char* stream, char* out, size_t len);
// Path of one stream's file of a session, whether or not it exists yet; the label is taken from
// the session's other files. False when the session has no files.
bool streamPath(int number, const char* stream, char* out, size_t len);
// Numbers of the sessions that have a file of this stream, newest first. Reads the directory only.
int withStream(const char* stream, int* out, int cap);
// Full paths of all files belonging to a session on the SD card.
int listFiles(int number, char out[][96], int maxFiles);

// Both refuse while a session is recording.
bool rename(int number, const char* label);
bool remove(int number);
// Revalidate the duration before deleting. Caller rescans once after the batch.
bool removeShort(int index);

}  // namespace recordings
