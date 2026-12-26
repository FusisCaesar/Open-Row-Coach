#pragma once

// Host stand-in for the Arduino Preferences class: an in-memory NVS with a bounded number of
// entries and switches to make writes fail, so storage code can be tested without a device.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

struct FakeNvs {
    struct Item {
        bool blob = false;
        std::vector<uint8_t> data;
    };
    static std::map<std::string, std::map<std::string, Item>>& store() {
        static std::map<std::string, std::map<std::string, Item>> s;
        return s;
    }
    static size_t& capacity() {  // entries in the partition
        static size_t c = 630;
        return c;
    }
    static int& failWrites() {  // fail this many upcoming writes, -1 = every write
        static int f = 0;
        return f;
    }
    static bool& failOpen() {
        static bool f = false;
        return f;
    }
    static int& writes() {
        static int w = 0;
        return w;
    }
    static size_t blobEntries(size_t bytes) { return 2 + (bytes + 31) / 32; }
    static size_t used() {
        size_t total = 0;
        for (auto& ns : store())
            for (auto& kv : ns.second) total += kv.second.blob ? blobEntries(kv.second.data.size()) : 1;
        return total;
    }
    static void reset() {
        store().clear();
        capacity() = 630;
        failWrites() = 0;
        failOpen() = false;
        writes() = 0;
    }
    static bool takeFailure() {
        writes()++;
        if (failWrites() == 0) return false;
        if (failWrites() > 0) failWrites()--;
        return true;
    }
};

class Preferences {
public:
    bool begin(const char* name, bool readOnly = false) {
        if (FakeNvs::failOpen()) return false;
        ns_ = name;
        readOnly_ = readOnly;
        open_ = true;
        FakeNvs::store()[ns_];
        return true;
    }
    void end() { open_ = false; }

    size_t putBytes(const char* key, const void* value, size_t len) {
        if (!open_ || readOnly_ || FakeNvs::takeFailure()) return 0;
        auto& m = FakeNvs::store()[ns_];
        // The old copy stays until the new one is complete, so both count while writing.
        if (FakeNvs::used() + FakeNvs::blobEntries(len) > FakeNvs::capacity()) return 0;
        FakeNvs::Item item;
        item.blob = true;
        item.data.assign((const uint8_t*)value, (const uint8_t*)value + len);
        m[key] = item;
        return len;
    }
    size_t getBytesLength(const char* key) {
        auto& m = FakeNvs::store()[ns_];
        auto it = m.find(key);
        return (it != m.end() && it->second.blob) ? it->second.data.size() : 0;
    }
    size_t getBytes(const char* key, void* buf, size_t max) {
        auto& m = FakeNvs::store()[ns_];
        auto it = m.find(key);
        if (it == m.end() || !it->second.blob || it->second.data.size() > max) return 0;
        memcpy(buf, it->second.data.data(), it->second.data.size());
        return it->second.data.size();
    }
    size_t putUChar(const char* key, uint8_t v) {
        if (!open_ || readOnly_ || FakeNvs::takeFailure()) return 0;
        FakeNvs::Item item;
        item.data.assign(1, v);
        FakeNvs::store()[ns_][key] = item;
        return 1;
    }
    uint8_t getUChar(const char* key, uint8_t def = 0) {
        auto& m = FakeNvs::store()[ns_];
        auto it = m.find(key);
        return (it != m.end() && !it->second.blob && !it->second.data.empty()) ? it->second.data[0] : def;
    }
    bool isKey(const char* key) {
        auto& m = FakeNvs::store()[ns_];
        return m.find(key) != m.end();
    }
    bool remove(const char* key) {
        if (!open_ || readOnly_ || FakeNvs::takeFailure()) return false;
        return FakeNvs::store()[ns_].erase(key) > 0;
    }
    size_t freeEntries() {
        size_t u = FakeNvs::used();
        return u >= FakeNvs::capacity() ? 0 : FakeNvs::capacity() - u;
    }

private:
    std::string ns_;
    bool readOnly_ = false;
    bool open_ = false;
};
