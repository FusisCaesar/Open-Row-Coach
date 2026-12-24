// Optional local IMU recorder for sticks3_cal. No radio traffic or Tab5 changes.
// The wire format is shared with tools/stick_cal.py. One recording per stick;
// only a confirmed menu action or USB command can erase it. Never erase during sampling.
#pragma once

#include <esp_partition.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>

namespace oarcal {

constexpr uint32_t MAGIC = 0x314C4143;  // CAL1, little endian
constexpr size_t SAMPLES = 40;
struct Sample {
    uint32_t elapsedUs;
    int16_t accel[3];  // 2048 counts/g
    int16_t gyro[3];   // 16 counts/(degree/s)
    int16_t angle, feather, tilt;  // same deci-degrees and missing values as on the radio
    uint16_t strokes;
};

// Each block can be verified independently, including after a power loss.
struct Block {
    uint32_t magic, index;
    uint16_t id, count;
    uint32_t imu;
    uint64_t startUs;
    char build[36];
    Sample samples[SAMPLES];
    uint32_t crc;
};
static_assert(sizeof(Sample) == 24 && sizeof(Block) == 1024 && offsetof(Block, crc) == 1020);

enum State { ERROR_FLASH, PREP, READY, REC, SAVED, FULL, PARTIAL };
static State state = ERROR_FLASH;
static const esp_partition_t* flash = nullptr;
static Block block;
static uint16_t id;
static uint32_t blocks = 0;

inline bool active() { return state == REC; }
inline const char* status() {
    static const char* const names[] = {"ERROR", "PREP", "READY", "REC", "SAVED", "FULL", "PARTIAL"};
    return names[state];
}
inline uint32_t capacity() { return flash->size / sizeof(Block); }
inline uint32_t crc() {
    return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(&block), offsetof(Block, crc));
}
inline bool readBlock(uint32_t i) {
    return esp_partition_read(flash, i * sizeof(Block), &block, sizeof(Block)) == ESP_OK;
}

inline void begin(uint16_t stick) {
    id = stick;
    flash = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "oarcal");
    if (!flash) return;
    // A new partition may contain an old filesystem. Do not treat it as
    // erased, or automatically destroy it. Check the entire blank range.
    uint64_t start = 0;
    for (uint32_t i = 0; i < capacity(); ++i) {
        if (!readBlock(i)) return;
        if (block.magic == UINT32_MAX) {
            if (blocks) { state = SAVED; return; }
            const auto* bytes = reinterpret_cast<const uint8_t*>(&block);
            if (std::all_of(bytes, bytes + sizeof(block), [](uint8_t b) { return b == 0xff; })) continue;
        }
        if (!i) start = block.startUs;
        if (block.magic != MAGIC || block.id != id || block.index != i || blocks != i ||
            block.startUs != start || !block.count || block.count > SAMPLES || crc() != block.crc) {
            state = blocks ? PARTIAL : PREP;
            return;
        }
        ++blocks;
    }
    state = blocks ? FULL : READY;
}

inline void flush() {
    if (!block.count) return;
    block.index = blocks;
    block.crc = crc();
    if (esp_partition_write(flash, blocks * sizeof(Block), &block, sizeof(Block)) != ESP_OK) {
        state = ERROR_FLASH;
        return;
    }
    ++blocks;
    block.count = 0;
    if (blocks == capacity()) state = FULL;
}

inline void toggle(uint32_t imu, const char* build) {
    if (active()) {
        flush();
        if (active()) state = blocks ? SAVED : READY;
    } else if (state == READY) {
        memset(&block, 0, sizeof(block));
        block.magic = MAGIC;
        block.id = id;
        block.imu = imu;
        block.startUs = esp_timer_get_time();
        snprintf(block.build, sizeof(block.build), "%s", build);
        state = REC;
    }
}

inline int16_t quantize(float value) {
    return (int16_t)lroundf(fmaxf(-32768.0f, fminf(32767.0f, value)));
}

inline void sample(uint64_t us, const float* a, const float* w, int16_t angle, int16_t feather,
                   int16_t tilt, uint16_t strokes) {
    Sample& p = block.samples[block.count++];
    p.elapsedUs = us - block.startUs;
    for (int k = 0; k < 3; ++k) {
        p.accel[k] = quantize(a[k] * 2048);
        p.gyro[k] = quantize(w[k] * 16);
    }
    p.angle = angle;
    p.feather = feather;
    p.tilt = tilt;
    p.strokes = strokes;
    if (block.count == SAMPLES) flush();
}

// Both entry points confirm deletion before calling this. Only USB may
// prepare unrecognised storage; the menu is limited to known recordings.
inline bool hasRecording() {
    return blocks && (state == SAVED || state == FULL || state == PARTIAL);
}

inline bool erase(void (*progress)(unsigned) = nullptr) {
    if (!flash || active()) return false;
    constexpr size_t chunk = 65536;
    for (size_t at = 0; at < flash->size; at += chunk) {
        size_t n = std::min<size_t>(chunk, flash->size - at);
        if (esp_partition_erase_range(flash, at, n) != ESP_OK) {
            state = ERROR_FLASH;
            return false;
        }
        if (at == 0) blocks = 0;  // the recording header is gone, even if a later chunk fails
        if (progress) progress((at + n) * 100 / flash->size);
        delay(1);
    }
    state = READY;
    return true;
}

// K? status, K<number> indexed block read, K!<stick id> explicitly prepare
// the partition on shore. A dropped USB reply can simply be requested again.
inline void command() {
    char cmd[12] = {};
    size_t n = Serial.readBytesUntil('\n', cmd, sizeof(cmd) - 1);
    char confirm[8];
    snprintf(confirm, sizeof(confirm), "!%04X", id);
    if (active() || !flash) {
        Serial.printf("[cal] ERR %s\n", status());
    } else if (!strcmp(cmd, "?")) {
        Serial.printf("[cal] %04X %s %lu\n", id, status(), (unsigned long)blocks);
    } else if (!strcmp(cmd, confirm)) {
        Serial.println(erase() ? "[cal] READY" : "[cal] ERR erase failed");
    } else {
        char* end;
        unsigned long index = strtoul(cmd, &end, 10);
        if (!n || *end || index >= blocks || !readBlock(index)) {
            Serial.println("[cal] ERR invalid block");
            return;
        }
        Serial.printf("[cal] DATA %lu\n", index);
        Serial.write(reinterpret_cast<const uint8_t*>(&block), sizeof(block));
    }
}

}  // namespace oarcal
