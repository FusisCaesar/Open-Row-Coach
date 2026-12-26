#include <Arduino.h>
#include <SD_MMC.h>

#include "logger.h"
#include "recordings.h"
#include "training_history.h"

namespace training_history {

namespace {

constexpr const char* STREAM = "training";

class SdFile : public File {
public:
    explicit SdFile(::File f) : f_(f) {}
    ~SdFile() override { f_.close(); }

    bool readLine(char* out, size_t cap) override {
        if (!f_.available()) return false;
        size_t n = 0;
        while (f_.available()) {
            int c = f_.read();
            if (c < 0 || c == '\n') break;
            if (c != '\r' && n + 1 < cap) out[n++] = (char)c;
        }
        out[n] = 0;
        return true;
    }

    bool write(const char* text) override {
        size_t len = strlen(text);
        return f_.write((const uint8_t*)text, len) == len;
    }

private:
    ::File f_;
};

class SdFs : public Fs {
public:

    training_history::File* open(int session, Mode mode) override {
        char path[96];
        if (!logger::sdReady() || !recordings::streamPath(session, STREAM, path, sizeof(path))) return nullptr;
        ::File f = SD_MMC.open(path, mode == Mode::Read ? FILE_READ : FILE_WRITE);
        if (!f) return nullptr;
        return new SdFile(f);
    }

    bool remove(int session) override {
        char path[96];
        if (!logger::sdReady() || !recordings::streamPath(session, STREAM, path, sizeof(path))) return false;
        return SD_MMC.remove(path);
    }

    int sessions(int* out, int cap) override { return logger::sdReady() ? recordings::withStream(STREAM, out, cap) : 0; }
};

SdFs sd;

}  // namespace

void useSd() { setFs(&sd); }

}  // namespace training_history
