#include "tiles.h"

#include <HTTPClient.h>
#include <M5Unified.h>
#include <NetworkClientSecure.h>
#include <esp_heap_caps.h>

#include <atomic>

#include "cloud.h"
#include "map_job.h"
#include "net.h"

namespace tiles {
namespace {

constexpr int SLOTS = 32;  // 4 MB of PSRAM; a screen needs up to 28
constexpr int QUEUE = 32;
constexpr int FAILS = 16;
constexpr uint32_t RETRY_MS = 15000;
constexpr size_t TILE_BYTES = SIZE * SIZE * 2;
constexpr const char* USER_AGENT = "OpenRowCoach/1.0 (rowing monitor; area picker)";

struct Key {
    int z = -1, x = 0, y = 0;
    bool operator==(const Key& o) const { return z == o.z && x == o.x && y == o.y; }
};

struct Slot {
    Key k;
    uint32_t used = 0;
    uint16_t* px = nullptr;
};

struct Fail {
    Key k;
    uint32_t at = 0;
};

Slot slots[SLOTS];
Fail fails[FAILS];
int failNext = 0;
Key queue[QUEUE];
int queued = 0;
Key inflight;
uint32_t useCounter = 0;
uint32_t generation = 0;
SemaphoreHandle_t mtx = nullptr;
TaskHandle_t task = nullptr;
std::atomic<uint32_t> ver{0};

Slot* find(const Key& k) {
    for (Slot& s : slots)
        if (s.px && s.k == k) return &s;
    return nullptr;
}

bool recentlyFailed(const Key& k) {
    for (const Fail& f : fails)
        if (f.k == k && millis() - f.at < RETRY_MS) return true;
    return false;
}

// Reuse one bounded PSRAM buffer instead of growing a String for each PNG.
class PngBuffer : public Stream {
public:
    static constexpr size_t CAP = 256 * 1024;
    uint8_t* data = (uint8_t*)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t len = 0;
    ~PngBuffer() { free(data); }
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t* bytes, size_t n) override {
        if (!data || n > CAP - len) return 0;
        memcpy(data + len, bytes, n);
        len += n;
        return n;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
};

bool fetch(HTTPClient& http, NetworkClientSecure& client, M5Canvas& dec, PngBuffer& png, const Key& k) {
    char url[80];
    snprintf(url, sizeof(url), "https://tile.openstreetmap.org/%d/%d/%d.png", k.z, k.x, k.y);
    if (!http.begin(client, url)) return false;
    int code = http.GET();
    bool ok = false;
    if (code == HTTP_CODE_OK && http.getSize() <= (int)png.CAP) {
        png.len = 0;
        int got = http.writeToStream(&png);
        vTaskDelay(1);
        ok = got > 0 && (size_t)got == png.len && dec.drawPng(png.data, png.len, 0, 0);
    }
    http.end();
    if (!ok) {
        client.stop();
        Serial.printf("[tiles] %s failed, HTTP %d\n", url, code);
    }
    return ok;
}

void run(void*) {
    M5Canvas dec;
    dec.setColorDepth(16);
    dec.setPsram(true);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        xSemaphoreTake(mtx, portMAX_DELAY);
        bool pending = queued > 0;
        uint32_t batch = generation;
        xSemaphoreGive(mtx);
        if (!pending || !net::connected() || mapjob::busy() || cloud::busy()) continue;

        // A burst shares a TLS connection, but releases it (and BLE) when
        // the queue drains. Never wait for the radio with the cache locked.
        net::Transfer transfer("tiles");
        if (!transfer) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        PngBuffer png;
        if (!png.data || (!dec.getBuffer() && !dec.createSprite(SIZE, SIZE))) {
            Serial.println("[tiles] out of PSRAM");
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        NetworkClientSecure client;
        client.setInsecure();  // public map imagery; nothing secret is sent
        HTTPClient http;
        http.setReuse(true);
        http.setUserAgent(USER_AGENT);
        http.setConnectTimeout(8000);
        http.setTimeout(10000);
        unsigned loaded = 0, failed = 0;
        uint32_t start = millis();
        while (net::connected() && !mapjob::busy() && !cloud::busy()) {
            Key k;
            xSemaphoreTake(mtx, portMAX_DELAY);
            bool have = batch == generation && queued > 0;
            if (have) k = queue[--queued];  // newest request first
            inflight = have ? k : Key();
            xSemaphoreGive(mtx);
            if (!have) break;

            dec.fillSprite(0xC618);
            bool ok = fetch(http, client, dec, png, k);
            vTaskDelay(pdMS_TO_TICKS(5));
            xSemaphoreTake(mtx, portMAX_DELAY);
            inflight = Key();
            if (batch != generation) {
                xSemaphoreGive(mtx);
                break;
            }
            if (!ok) {
                failed++;
                fails[failNext] = {k, millis()};
                failNext = (failNext + 1) % FAILS;
                xSemaphoreGive(mtx);
                continue;
            }

            Slot* s = find(k);
            if (!s) {
                s = &slots[0];
                for (Slot& c : slots) {
                    if (!c.px) {
                        s = &c;
                        break;
                    }
                    if (c.used < s->used) s = &c;
                }
                if (!s->px) s->px = (uint16_t*)heap_caps_malloc(TILE_BYTES, MALLOC_CAP_SPIRAM);
            }
            if (s->px) {
                memcpy(s->px, dec.getBuffer(), TILE_BYTES);
                s->k = k;
                s->used = ++useCounter;
                loaded++;
                ver++;
            } else {
                failed++;
            }
            xSemaphoreGive(mtx);
            if (loaded == 1) net::logMemory("first tile");
        }
        client.stop();
        Serial.printf("[tiles] loaded=%u failed=%u in %lu ms\n", loaded, failed, (unsigned long)(millis() - start));
    }
}

}  // namespace

void begin() {
    mtx = xSemaphoreCreateMutex();
    if (!mtx || xTaskCreatePinnedToCore(run, "tiles", 12288, nullptr, 1, &task, 1) != pdPASS)
        Serial.println("[tiles] cannot start worker");
}

void beginFrame() {
    if (!mtx) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    queued = 0;
    xSemaphoreGive(mtx);
}

void lock() { if (mtx) xSemaphoreTake(mtx, portMAX_DELAY); }
void unlock() { if (mtx) xSemaphoreGive(mtx); }

const uint16_t* get(int z, int x, int y) {
    if (!task) return nullptr;
    int n = 1 << z;
    if (y < 0 || y >= n) return nullptr;
    x = ((x % n) + n) % n;
    Key k{z, x, y};
    if (Slot* s = find(k)) {
        s->used = ++useCounter;
        return s->px;
    }
    bool already = inflight == k;
    for (int i = 0; i < queued; i++) already |= queue[i] == k;
    if (!already && queued < QUEUE && !recentlyFailed(k)) {
        queue[queued++] = k;
        xTaskNotifyGive(task);
    }
    return nullptr;
}

uint32_t version() { return ver; }

void clear() {
    if (!mtx) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    generation++;
    inflight = Key();
    queued = 0;
    for (Slot& s : slots) {
        free(s.px);
        s = Slot();
    }
    xSemaphoreGive(mtx);
}

}  // namespace tiles
