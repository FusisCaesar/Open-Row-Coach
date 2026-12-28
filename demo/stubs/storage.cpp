// Stand-ins for the SD card: no recordings, no maps, no log files. Trainings are kept in memory.
#include <map>
#include <string>

#include "logger.h"
#include "map_data.h"
#include "nvs_backup.h"
#include "recordings.h"
#include "review.h"
#include "training_history.h"

namespace logger {
bool begin() { return false; }
bool sdReady() { return false; }
void setSessionLabel(const char*, bool) {}
int startSession() { return -1; }
void endSession(const session_sync::Intent&) {}
bool sessionOpen() { return false; }
bool closing() { return false; }
int sessionNumber() { return -1; }
void setRawEnabled(bool) {}
bool rawActive() { return false; }
void write(Stream, const char*) {}
uint32_t dropped() { return 0; }
bool diagnosticError() { return false; }
bool flushAll(uint32_t) { return true; }
void listFiles(Print&, int) {}
bool receiveFile(::Stream&, const char*, uint32_t, uint32_t, Print&) { return false; }
bool sendFile(::Stream&, const char*) { return false; }
bool formatCard(Print&) { return false; }
}  // namespace logger

namespace nvs_backup {
void begin() {}
void markDirty() {}
void poll() {}
bool save() { return false; }
}  // namespace nvs_backup

namespace recordings {
void scan() {}
int count() { return 0; }
bool get(int, Info&) { return false; }
bool pathOf(int, const char*, char*, size_t) { return false; }
bool streamPath(int, const char*, char*, size_t) { return false; }
int withStream(const char*, int*, int) { return 0; }
int listFiles(int, char[][96], int) { return 0; }
bool rename(int, const char*) { return false; }
bool remove(int) { return false; }
bool removeShort(int) { return false; }
}  // namespace recordings

namespace review {
namespace {
Summary none;
}
bool load(int) { return false; }
void unload() {}
bool loaded() { return false; }
const Summary& summary() { return none; }
int count() { return 0; }
float elapsed(int) { return 0; }
float speed(int) { return 0; }
float split(int) { return 0; }
float rate(int) { return 0; }
float hr(int) { return 0; }
int trackCount() { return 0; }
const double* trackLat() { return nullptr; }
const double* trackLon() { return nullptr; }
const uint16_t* trackColor() { return nullptr; }
bool trackBounds(double&, double&, double&, double&) { return false; }
void speedScale(float& slow, float& fast) { slow = fast = 0; }
}  // namespace review

namespace mapdata {
namespace {
Map none;
}
void begin() {}
Guard::Guard() {}
Guard::~Guard() {}
void update(double, double, bool) {}
const Map& current() { return none; }
bool loaded() { return false; }
int fileCount() { return 0; }
bool fileInfo(int, FileInfo&) { return false; }
bool removeFile(int) { return false; }
bool renameFile(int, const char*) { return false; }
bool show(const char*) { return false; }
bool showIndex(int) { return false; }
void release() {}
bool held() { return false; }
bool project(double, double, int32_t&, int32_t&) { return false; }
bool centerLatLon(double&, double&) { return false; }
}  // namespace mapdata

namespace training_history {
namespace {

struct MemFile : File {
    std::map<int, std::string>& files;
    int session;
    size_t pos = 0;
    MemFile(std::map<int, std::string>& f, int s, Mode m) : files(f), session(s) {
        if (m == Mode::Write) files[s] = "";
    }
    bool readLine(char* out, size_t cap) override {
        const std::string& text = files[session];
        if (pos >= text.size()) return false;
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        snprintf(out, cap, "%s", text.substr(pos, end - pos).c_str());
        pos = end + 1;
        return true;
    }
    bool write(const char* text) override {
        files[session] += text;
        return true;
    }
};

struct MemFs : Fs {
    std::map<int, std::string> files;
    File* open(int session, Mode mode) override {
        if (mode == Mode::Read && !files.count(session)) return nullptr;
        return new MemFile(files, session, mode);
    }
    bool remove(int session) override { return files.erase(session) > 0; }
    int sessions(int* out, int cap) override {
        int n = 0;
        for (auto it = files.rbegin(); it != files.rend() && n < cap; ++it) out[n++] = it->first;
        return n;
    }
};
MemFs memFs;

}  // namespace

void useSd() { setFs(&memFs); }

}  // namespace training_history
