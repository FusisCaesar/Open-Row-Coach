#include "oar_cache.h"
#include "i18n.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <SD_MMC.h>
#include <WiFiClientSecure.h>
#include <mbedtls/sha256.h>

#include "logger.h"
#include "metrics.h"
#include "net.h"
#include "oar_control.h"
#include "ota.h"

namespace oarcache {
namespace {
using oarpkg::Header;

constexpr const char* META = "https://fusiscaesar.github.io/Open-Row-Coach/firmware/sticks3.ota";
constexpr const char* APP = "https://fusiscaesar.github.io/Open-Row-Coach/firmware/sticks3.firmware.bin";
constexpr const char* SLOT[] = {"/oar-a.ota", "/oar-b.ota"};
const char* noCard() { return i18n::pick("SD card required for sensor updates", "SD-kaart nodig voor sensorupdates"); }
const char* noKey() { return i18n::pick("Sensor updates disabled: no release key", "Sensorupdates uit: releasesleutel ontbreekt"); }
const char* stopRecording() { return i18n::pick("Stop recording before downloading", "Stop de opname voor het downloaden"); }

// Only the owner of state.busy touches the files and scratch buffer. The
// spinlock protects small UI snapshots, never SD, network or crypto calls.
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
struct Guard {
    Guard() { portENTER_CRITICAL(&mux); }
    ~Guard() { portEXIT_CRITICAL(&mux); }
};
View state{};
uint8_t buffer[4096];
int active = -1;
File reader;
bool reading = false;
size_t remaining = 0;

bool claim(const char* message) {
    Guard lock;
    if (state.busy) return false;
    state.busy = true;
    state.percent = 0;
    strlcpy(state.message, message, sizeof(state.message));
    return true;
}

void status(const char* message, bool done = false) {
    Guard lock;
    strlcpy(state.message, message, sizeof(state.message));
    if (done) state.busy = false;
}

void progress(int percent) {
    Guard lock;
    state.percent = percent;
}

void setVersion(bool cached, const char* version) {
    Guard lock;
    strlcpy(cached ? state.cached : state.version, version, sizeof(state.version));
    state.ready = state.cached[0] != 0;
    state.available = state.version[0] && (!state.ready || oarpkg::newer(state.version, state.cached));
}

bool recording() {
    return logger::sessionOpen() || metrics::view().state == metrics::State::Running;
}

// On success leave this same file positioned at byte zero of the app.
bool validate(File& f, Header& h) {
    if (!f || f.read(reinterpret_cast<uint8_t*>(&h), sizeof(h)) != sizeof(h) ||
        !oarpkg::verify(h) || f.size() != sizeof(h) + h.size) return false;
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    bool ok = mbedtls_sha256_starts(&ctx, 0) == 0;
    for (size_t pos = 0; ok && pos < h.size;) {
        size_t n = min(sizeof(buffer), size_t(h.size - pos));
        ok = f.read(buffer, n) == n && mbedtls_sha256_update(&ctx, buffer, n) == 0;
        pos += n;
        if (pos % (128 * 1024) == 0) vTaskDelay(1);
    }
    uint8_t digest[32];
    ok = ok && mbedtls_sha256_finish(&ctx, digest) == 0 && !memcmp(digest, h.sha256, sizeof(digest));
    mbedtls_sha256_free(&ctx);
    return ok && f.seek(sizeof(h));
}

// An interrupted write only damages the inactive slot. No separate pointer
// or rename has to survive a reset; recover the newest complete signed file.
const char* recover() {
    active = -1;
    Header best{};
    bool found = false;
    for (int i = 0; i < 2; ++i) {
        if (!SD_MMC.exists(SLOT[i])) continue;
        found = true;
        File f = SD_MMC.open(SLOT[i], FILE_READ);
        Header h{};
        if (validate(f, h) && (active < 0 || oarpkg::newer(h.version, best.version))) {
            best = h;
            active = i;
        }
    }
    setVersion(true, best.version);
    if (active >= 0) return i18n::pick("Sensor update ready offline", "Sensorupdate offline beschikbaar");
    return found ? i18n::pick("Invalid sensor package - download again", "Ongeldig sensorpakket - download opnieuw") : i18n::pick("No sensor update on SD", "Geen sensorupdate op SD");
}

void scan(void*) {
    const char* result = recover();
    Serial.printf("[oar-update] boot: %s %s\n", result, view().cached);
    status(result, true);
    vTaskDelete(nullptr);
}

// Exactly one fixed-length metadata record or a signed number of app bytes.
// Never use a server-supplied URL or size for an allocation or SD write.
const char* fetch(Header& h, File* file) {
    WiFiClientSecure client;
    client.setInsecure();  // authenticity is anchored in the pinned release key
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.setTimeout(15000);
    http.setConnectTimeout(15000);
    if (!http.begin(client, file ? APP : META)) return i18n::pick("Cannot reach sensor release server", "Updateserver voor sensoren onbereikbaar");
    int code = http.GET();
    if (code == 404 && !file) return i18n::pick("No signed sensor release published", "Geen ondertekende sensorversie beschikbaar");
    if (code != 200) return i18n::pick("Sensor release request failed", "Sensorversie ophalen mislukt");
    size_t total = file ? h.size : sizeof(h);
    if (http.getSize() != int(total)) return i18n::pick("Sensor package size mismatch", "Onjuiste grootte van sensorpakket");
    auto* stream = http.getStreamPtr();
    if (!stream) return i18n::pick("Sensor download interrupted", "Sensordownload onderbroken");
    uint32_t started = millis(), last = started;
    for (size_t pos = 0; pos < total;) {
        if (recording()) return stopRecording();
        if (millis() - started > 180000 || millis() - last > 8000) return i18n::pick("Sensor download timed out", "Sensordownload duurde te lang");
        int avail = stream->available();
        if (avail <= 0) {
            if (!http.connected()) return i18n::pick("Sensor download interrupted", "Sensordownload onderbroken");
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        size_t want = min(min(sizeof(buffer), total - pos), size_t(avail));
        size_t n = stream->readBytes(buffer, want);
        if (!n || n > want) return i18n::pick("Sensor download interrupted", "Sensordownload onderbroken");
        if (file) {
            if (file->write(buffer, n) != n) return i18n::pick("SD write failed - check free space", "SD-schrijffout - controleer vrije ruimte");
        } else {
            memcpy(reinterpret_cast<uint8_t*>(&h) + pos, buffer, n);
        }
        pos += n;
        last = millis();
        if (file) progress(int(pos * 99 / total));  // 100 only after readback
    }
    return nullptr;
}

const char* checkRelease(Header& h) {
    setVersion(false, "");
    if (auto error = fetch(h, nullptr)) return error;
    if (!oarpkg::verify(h)) return i18n::pick("Invalid signature or incompatible sensor release", "Ongeldige handtekening of ongeschikte sensorversie");
    setVersion(false, h.version);
    return nullptr;
}

const char* save() {
    Header h{};
    if (auto error = checkRelease(h)) return error;
    if (!view().available) return i18n::pick("Cached sensor firmware is up to date", "Sensorfirmware op SD is actueel");
    if (recording()) return stopRecording();
    Serial.printf("[oar-update] downloading %s (%u bytes)\n", h.version, (unsigned)h.size);
    status(i18n::pick("Downloading sensor firmware...", "Sensorfirmware downloaden..."));
    int next = active == 0 ? 1 : 0;
    File f = SD_MMC.open(SLOT[next], FILE_WRITE);
    if (!f || f.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h)) != sizeof(h))
        return i18n::pick("Cannot write sensor update to SD", "Sensorupdate opslaan op SD mislukt");
    if (auto error = fetch(h, &f)) return error;
    f.close();
    status(i18n::pick("Verifying sensor firmware on SD...", "Sensorfirmware op SD controleren..."));
    f = SD_MMC.open(SLOT[next], FILE_READ);
    Header saved{};
    if (!validate(f, saved) || memcmp(&saved, &h, sizeof(h))) return i18n::pick("Sensor package verification failed", "Controle van sensorpakket mislukt");
    active = next;
    setVersion(true, h.version);
    progress(100);
    return i18n::pick("Sensor update ready offline", "Sensorupdate offline beschikbaar");
}

void worker(void*) {
    const char* result;
    {
        net::Transfer transfer("oar-update", net::Transfer::Mode::Exclusive);
        if (!transfer || oarctl::busy() || ota::busy()) result = i18n::pick("Radio busy - try again", "Radio bezet - probeer opnieuw");
        else if (recording()) result = stopRecording();
        else if (!transfer.ensureConnected()) result = i18n::pick("Could not connect to Wi-Fi", "Wi-Fi-verbinding mislukt");
        else result = save();
    }
    Serial.printf("[oar-update] %s (%d%%)\n", result, view().percent);
    status(result, true);  // only release the cache after Wi-Fi clients and guard are gone
    vTaskDelete(nullptr);
}

}  // namespace

View view() {
    Guard lock;
    return state;
}

void begin() {
    if (!claim(i18n::pick("Checking SD for sensor updates...", "Sensorupdates zoeken op SD..."))) return;
    if (!oarpkg::configured()) status(noKey(), true);
    else if (!logger::sdReady()) status(noCard(), true);
    else if (xTaskCreatePinnedToCore(scan, "oar-scan", 8192, nullptr, 1, nullptr, 0) != pdPASS)
        status(i18n::pick("Cannot start sensor cache check", "Controle van sensorupdates starten mislukt"), true);
}

void checkWhileConnected() {
    if (!oarpkg::configured() || !logger::sdReady() || recording() || oarctl::busy() ||
        !claim(i18n::pick("Checking sensor release...", "Sensorversie controleren..."))) return;
    Header h{};
    const char* error = checkRelease(h);
    status(error ? error : view().available ? i18n::pick("Sensor update available", "Sensorupdate beschikbaar") : i18n::pick("Cached sensor firmware is up to date", "Sensorfirmware op SD is actueel"), true);
}

void download() {
    if (!claim(i18n::pick("Checking sensor release...", "Sensorversie controleren..."))) return;
    if (!oarpkg::configured()) status(noKey(), true);
    else if (!logger::sdReady()) status(noCard(), true);
    else if (recording()) status(stopRecording(), true);
    else if (oarctl::busy() || ota::busy() || net::transferring() || net::setupActive() || net::scanning())
        status(i18n::pick("Radio busy - try again", "Radio bezet - probeer opnieuw"), true);
    else if (xTaskCreatePinnedToCore(worker, "oar-download", 12288, nullptr, 1, nullptr, 0) != pdPASS)
        status(i18n::pick("Cannot start sensor download", "Sensordownload starten mislukt"), true);
}

bool open(Header& header) {
    if (!claim(i18n::pick("Verifying sensor update on SD...", "Sensorupdate op SD controleren..."))) return false;
    if (!oarpkg::configured() || !logger::sdReady() || active < 0) {
        status(!oarpkg::configured() ? noKey() : !logger::sdReady() ? noCard() : i18n::pick("No sensor update on SD", "Geen sensorupdate op SD"), true);
        return false;
    }
    reader = SD_MMC.open(SLOT[active], FILE_READ);
    Header h{};
    if (!validate(reader, h)) {
        reader.close();
        // Never silently substitute a different version in a confirmed install.
        recover();
        status(active >= 0 ? i18n::pick("SD package changed - review again", "SD-pakket gewijzigd - controleer opnieuw") : i18n::pick("Invalid sensor package - download again", "Ongeldig sensorpakket - download opnieuw"), true);
        return false;
    }
    header = h;
    reading = true;
    remaining = h.size;
    setVersion(true, h.version);
    status(i18n::pick("Sensor update ready offline", "Sensorupdate offline beschikbaar"));
    return true;
}

bool read(uint8_t* data, size_t len) {
    if (!reading || !data || len > remaining) return false;
    if (!reader || reader.read(data, len) != len) {
        remaining = 0;
        setVersion(true, "");
        status(i18n::pick("Cannot read sensor package from SD", "Sensorpakket lezen van SD mislukt"));
        return false;
    }
    remaining -= len;
    return true;
}

void close() {
    if (!reading) return;
    reader.close();
    reading = false;
    remaining = 0;
    if (!view().ready) recover();
    Guard lock;
    state.busy = false;
}
}  // namespace oarcache
