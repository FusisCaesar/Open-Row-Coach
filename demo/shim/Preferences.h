#pragma once

// In-memory NVS. The demo starts from factory defaults on every load; changes made while it runs
// (language, theme, trainings) last until the page is reloaded.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

#include "Arduino.h"

class Preferences {
public:
    bool begin(const char* name, bool readOnly = false) {
        ns_ = name;
        readOnly_ = readOnly;
        open_ = true;
        store()[ns_];
        return true;
    }
    void end() { open_ = false; }
    bool clear() {
        if (!open_ || readOnly_) return false;
        store()[ns_].clear();
        return true;
    }
    bool remove(const char* key) { return open_ && !readOnly_ && store()[ns_].erase(key) > 0; }
    bool isKey(const char* key) { return store()[ns_].count(key) > 0; }
    size_t freeEntries() { return 400; }

    size_t putBytes(const char* key, const void* v, size_t len) {
        if (!open_ || readOnly_) return 0;
        store()[ns_][key].assign((const uint8_t*)v, (const uint8_t*)v + len);
        return len;
    }
    size_t getBytesLength(const char* key) {
        auto& m = store()[ns_];
        auto it = m.find(key);
        return it == m.end() ? 0 : it->second.size();
    }
    size_t getBytes(const char* key, void* buf, size_t max) {
        auto& m = store()[ns_];
        auto it = m.find(key);
        if (it == m.end() || it->second.size() > max) return 0;
        memcpy(buf, it->second.data(), it->second.size());
        return it->second.size();
    }

    size_t putUChar(const char* k, uint8_t v) { return putBytes(k, &v, sizeof(v)); }
    size_t putBool(const char* k, bool v) { return putUChar(k, v ? 1 : 0); }
    size_t putUShort(const char* k, uint16_t v) { return putBytes(k, &v, sizeof(v)); }
    size_t putFloat(const char* k, float v) { return putBytes(k, &v, sizeof(v)); }
    size_t putString(const char* k, const char* v) { return putBytes(k, v, strlen(v) + 1) ? strlen(v) : 0; }
    String getString(const char* k, const char* def = "") {
        auto& m = store()[ns_];
        auto it = m.find(k);
        if (it == m.end() || it->second.empty()) return String(def);
        return String((const char*)it->second.data());
    }
    uint8_t getUChar(const char* k, uint8_t def = 0) { return get<uint8_t>(k, def); }
    bool getBool(const char* k, bool def = false) { return getUChar(k, def ? 1 : 0) != 0; }
    uint16_t getUShort(const char* k, uint16_t def = 0) { return get<uint16_t>(k, def); }
    float getFloat(const char* k, float def = 0) { return get<float>(k, def); }

private:
    using Ns = std::map<std::string, std::vector<uint8_t>>;
    static std::map<std::string, Ns>& store() {
        static std::map<std::string, Ns> s;
        return s;
    }
    template <typename T>
    T get(const char* key, T def) {
        auto& m = store()[ns_];
        auto it = m.find(key);
        if (it == m.end() || it->second.size() != sizeof(T)) return def;
        T v;
        memcpy(&v, it->second.data(), sizeof(T));
        return v;
    }
    std::string ns_;
    bool readOnly_ = false;
    bool open_ = false;
};
