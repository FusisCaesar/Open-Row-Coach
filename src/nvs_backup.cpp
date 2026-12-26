#include "nvs_backup.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <string.h>

#include <atomic>
#include <vector>

#include "logger.h"

namespace nvs_backup {

namespace {

constexpr const char* BACKUP_PATH = "/rowing/nvs_backup.bin";
constexpr const char* TMP_PATH = "/rowing/nvs_backup.tmp";
constexpr uint32_t MAGIC = 0x524F5742u;  // "ROWB"
constexpr uint16_t VERSION = 1;
constexpr uint32_t DEBOUNCE_MS = 1500;

constexpr const char* NAMESPACES[] = {
    "rowing", "cloud", "net", "hr", "remote", "oars", "targets", "segments", "training",
};

struct Header {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    uint32_t crc32;
};

std::atomic<bool> dirty{false};
std::atomic<uint32_t> dirtyMs{0};

uint32_t calcCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

size_t countAppEntries() {
    size_t total = 0;
    for (const char* ns : NAMESPACES) {
        nvs_iterator_t it = nullptr;
        esp_err_t err = nvs_entry_find("nvs", ns, NVS_TYPE_ANY, &it);
        while (err == ESP_OK && it != nullptr) {
            ++total;
            err = nvs_entry_next(&it);
        }
        if (it) nvs_release_iterator(it);
    }
    return total;
}

void appendBytes(std::vector<uint8_t>& buf, const void* src, size_t n) {
    const uint8_t* p = (const uint8_t*)src;
    buf.insert(buf.end(), p, p + n);
}

bool restoreFromSd() {
    File f = SD_MMC.open(BACKUP_PATH, FILE_READ);
    if (!f) return false;
    size_t fsize = f.size();
    if (fsize < sizeof(Header) || fsize > 128 * 1024) {
        f.close();
        return false;
    }

    Header hdr{};
    if (f.read((uint8_t*)&hdr, sizeof(hdr)) != sizeof(hdr)) {
        f.close();
        return false;
    }
    if (hdr.magic != MAGIC || hdr.version != VERSION) {
        f.close();
        Serial.println("[nvs] backup header mismatch, skipping restore");
        return false;
    }

    size_t bodyLen = fsize - sizeof(Header);
    std::vector<uint8_t> body(bodyLen);
    if (bodyLen > 0 && f.read(body.data(), bodyLen) != bodyLen) {
        f.close();
        return false;
    }
    f.close();

    if (calcCrc32(body.data(), body.size()) != hdr.crc32) {
        Serial.println("[nvs] backup CRC mismatch, skipping restore");
        return false;
    }

    size_t pos = 0;
    uint16_t restored = 0;
    nvs_handle_t curHandle = 0;
    char curNs[16] = "";

    auto closeCur = [&]() {
        if (curHandle) {
            nvs_commit(curHandle);
            nvs_close(curHandle);
            curHandle = 0;
            curNs[0] = '\0';
        }
    };

    for (uint16_t i = 0; i < hdr.count; ++i) {
        if (pos + 1 > bodyLen) break;
        uint8_t nsLen = body[pos++];
        if (nsLen == 0 || nsLen > 15 || pos + nsLen + 1 > bodyLen) break;
        char ns[16];
        memcpy(ns, &body[pos], nsLen);
        ns[nsLen] = '\0';
        pos += nsLen;

        uint8_t keyLen = body[pos++];
        if (keyLen == 0 || keyLen > 15 || pos + keyLen + 3 > bodyLen) break;
        char key[16];
        memcpy(key, &body[pos], keyLen);
        key[keyLen] = '\0';
        pos += keyLen;

        nvs_type_t type = (nvs_type_t)body[pos++];
        uint16_t valLen = (uint16_t)body[pos] | ((uint16_t)body[pos + 1] << 8);
        pos += 2;
        if (pos + valLen > bodyLen) break;
        const uint8_t* val = &body[pos];
        pos += valLen;

        if (!curHandle || strcmp(curNs, ns) != 0) {
            closeCur();
            if (nvs_open(ns, NVS_READWRITE, &curHandle) != ESP_OK) {
                curHandle = 0;
                continue;
            }
            strlcpy(curNs, ns, sizeof(curNs));
        }

        esp_err_t err = ESP_FAIL;
        switch (type) {
            case NVS_TYPE_U8:
                if (valLen == 1) err = nvs_set_u8(curHandle, key, val[0]);
                break;
            case NVS_TYPE_I8:
                if (valLen == 1) err = nvs_set_i8(curHandle, key, (int8_t)val[0]);
                break;
            case NVS_TYPE_U16:
                if (valLen == 2) {
                    uint16_t v;
                    memcpy(&v, val, 2);
                    err = nvs_set_u16(curHandle, key, v);
                }
                break;
            case NVS_TYPE_I16:
                if (valLen == 2) {
                    int16_t v;
                    memcpy(&v, val, 2);
                    err = nvs_set_i16(curHandle, key, v);
                }
                break;
            case NVS_TYPE_U32:
                if (valLen == 4) {
                    uint32_t v;
                    memcpy(&v, val, 4);
                    err = nvs_set_u32(curHandle, key, v);
                }
                break;
            case NVS_TYPE_I32:
                if (valLen == 4) {
                    int32_t v;
                    memcpy(&v, val, 4);
                    err = nvs_set_i32(curHandle, key, v);
                }
                break;
            case NVS_TYPE_U64:
                if (valLen == 8) {
                    uint64_t v;
                    memcpy(&v, val, 8);
                    err = nvs_set_u64(curHandle, key, v);
                }
                break;
            case NVS_TYPE_I64:
                if (valLen == 8) {
                    int64_t v;
                    memcpy(&v, val, 8);
                    err = nvs_set_i64(curHandle, key, v);
                }
                break;
            case NVS_TYPE_STR: {
                std::vector<char> s(valLen + 1);
                if (valLen > 0) memcpy(s.data(), val, valLen);
                s[valLen] = '\0';
                err = nvs_set_str(curHandle, key, s.data());
                break;
            }
            case NVS_TYPE_BLOB:
                err = nvs_set_blob(curHandle, key, val, valLen);
                break;
            default:
                break;
        }
        if (err == ESP_OK) ++restored;
    }

    closeCur();
    Serial.printf("[nvs] restored %u settings from %s\n", (unsigned)restored, BACKUP_PATH);
    return restored > 0;
}

}  // namespace

void begin() {
    if (!logger::sdReady()) return;
    size_t existing = countAppEntries();
    if (existing == 0 && SD_MMC.exists(BACKUP_PATH)) {
        restoreFromSd();
    } else if (existing > 0 && !SD_MMC.exists(BACKUP_PATH)) {
        save();
    }
}

void markDirty() {
    dirtyMs.store(millis(), std::memory_order_relaxed);
    dirty.store(true, std::memory_order_release);
}

void poll() {
    if (!dirty.load(std::memory_order_acquire)) return;
    if ((uint32_t)(millis() - dirtyMs.load(std::memory_order_relaxed)) < DEBOUNCE_MS) return;
    dirty.store(false, std::memory_order_relaxed);
    if (logger::sdReady()) save();
}

bool save() {
    if (!logger::sdReady()) return false;

    std::vector<uint8_t> body;
    body.reserve(2048);
    uint16_t count = 0;

    for (const char* ns : NAMESPACES) {
        nvs_handle_t h = 0;
        if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) continue;

        nvs_iterator_t it = nullptr;
        esp_err_t err = nvs_entry_find("nvs", ns, NVS_TYPE_ANY, &it);
        while (err == ESP_OK && it != nullptr) {
            nvs_entry_info_t info{};
            nvs_entry_info(it, &info);

            uint8_t valBuf[8];
            std::vector<uint8_t> dynBuf;
            const uint8_t* valPtr = nullptr;
            size_t valLen = 0;
            bool ok = false;

            switch (info.type) {
                case NVS_TYPE_U8: {
                    uint8_t v = 0;
                    if (nvs_get_u8(h, info.key, &v) == ESP_OK) {
                        valBuf[0] = v;
                        valPtr = valBuf;
                        valLen = 1;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_I8: {
                    int8_t v = 0;
                    if (nvs_get_i8(h, info.key, &v) == ESP_OK) {
                        valBuf[0] = (uint8_t)v;
                        valPtr = valBuf;
                        valLen = 1;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_U16: {
                    uint16_t v = 0;
                    if (nvs_get_u16(h, info.key, &v) == ESP_OK) {
                        memcpy(valBuf, &v, 2);
                        valPtr = valBuf;
                        valLen = 2;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_I16: {
                    int16_t v = 0;
                    if (nvs_get_i16(h, info.key, &v) == ESP_OK) {
                        memcpy(valBuf, &v, 2);
                        valPtr = valBuf;
                        valLen = 2;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_U32: {
                    uint32_t v = 0;
                    if (nvs_get_u32(h, info.key, &v) == ESP_OK) {
                        memcpy(valBuf, &v, 4);
                        valPtr = valBuf;
                        valLen = 4;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_I32: {
                    int32_t v = 0;
                    if (nvs_get_i32(h, info.key, &v) == ESP_OK) {
                        memcpy(valBuf, &v, 4);
                        valPtr = valBuf;
                        valLen = 4;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_U64: {
                    uint64_t v = 0;
                    if (nvs_get_u64(h, info.key, &v) == ESP_OK) {
                        memcpy(valBuf, &v, 8);
                        valPtr = valBuf;
                        valLen = 8;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_I64: {
                    int64_t v = 0;
                    if (nvs_get_i64(h, info.key, &v) == ESP_OK) {
                        memcpy(valBuf, &v, 8);
                        valPtr = valBuf;
                        valLen = 8;
                        ok = true;
                    }
                    break;
                }
                case NVS_TYPE_STR: {
                    size_t need = 0;
                    if (nvs_get_str(h, info.key, nullptr, &need) == ESP_OK && need > 0 && need <= 4096) {
                        dynBuf.resize(need);
                        if (nvs_get_str(h, info.key, (char*)dynBuf.data(), &need) == ESP_OK) {
                            valPtr = dynBuf.data();
                            valLen = need > 0 ? need - 1 : 0;  // strip trailing NUL
                            ok = true;
                        }
                    }
                    break;
                }
                case NVS_TYPE_BLOB: {
                    size_t need = 0;
                    if (nvs_get_blob(h, info.key, nullptr, &need) == ESP_OK && need <= 4096) {
                        dynBuf.resize(need);
                        if (need == 0 || nvs_get_blob(h, info.key, dynBuf.data(), &need) == ESP_OK) {
                            valPtr = dynBuf.data();
                            valLen = need;
                            ok = true;
                        }
                    }
                    break;
                }
                default:
                    break;
            }

            if (ok && valLen <= 0xFFFFu) {
                uint8_t nsLen = (uint8_t)strlen(ns);
                uint8_t keyLen = (uint8_t)strlen(info.key);
                body.push_back(nsLen);
                appendBytes(body, ns, nsLen);
                body.push_back(keyLen);
                appendBytes(body, info.key, keyLen);
                body.push_back((uint8_t)info.type);
                body.push_back((uint8_t)(valLen & 0xFFu));
                body.push_back((uint8_t)((valLen >> 8) & 0xFFu));
                if (valLen > 0) appendBytes(body, valPtr, valLen);
                ++count;
            }

            err = nvs_entry_next(&it);
        }
        if (it) nvs_release_iterator(it);
        nvs_close(h);
    }

    Header hdr{};
    hdr.magic = MAGIC;
    hdr.version = VERSION;
    hdr.count = count;
    hdr.crc32 = calcCrc32(body.data(), body.size());

    File f = SD_MMC.open(TMP_PATH, FILE_WRITE);
    if (!f) return false;
    bool wrote = (f.write((const uint8_t*)&hdr, sizeof(hdr)) == sizeof(hdr)) &&
                 (body.empty() || f.write(body.data(), body.size()) == body.size());
    f.close();
    if (!wrote) {
        SD_MMC.remove(TMP_PATH);
        return false;
    }
    if (SD_MMC.exists(BACKUP_PATH)) SD_MMC.remove(BACKUP_PATH);
    if (!SD_MMC.rename(TMP_PATH, BACKUP_PATH)) {
        SD_MMC.remove(TMP_PATH);
        return false;
    }
    Serial.printf("[nvs] backed up %u settings (%u bytes) to %s\n", (unsigned)count,
                  (unsigned)(sizeof(hdr) + body.size()), BACKUP_PATH);
    return true;
}

}  // namespace nvs_backup
