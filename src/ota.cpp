#include "ota.h"
#include "i18n.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/sha256.h>

#include <atomic>
#include <cstring>

#include "logger.h"
#include "metrics.h"
#include "net.h"
#include "oar_cache.h"
#include "ota_version.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-dev"
#endif
#ifndef FW_VARIANT
#define FW_VARIANT "tab5"
#endif

namespace ota {
namespace {

constexpr const char* MANIFEST_URL = "https://fusiscaesar.github.io/Open-Row-Coach/ota.json";
constexpr int MIN_BATTERY_PCT = 20;

enum class JobKind : uint8_t { None, Check, Install };

SemaphoreHandle_t mtx = nullptr;
JobKind job = JobKind::None;
bool available = false;
char remoteVer[24] = "";
char remoteUrl[192] = "";
char remoteSha[65] = "";
size_t remoteSize = 0;

int curPct = 0;
char statusMsg[96] = "";
bool statusErr = false;
std::atomic<uint32_t> gen{1};
std::atomic<bool> writingFlash{false};

void bump() { gen++; }

void setStatus(const char* msg, bool err = false) {
    Serial.printf("[ota] %s%s\n", err ? "ERROR: " : "", msg);
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(statusMsg, msg, sizeof(statusMsg));
    statusErr = err;
    bump();
    xSemaphoreGive(mtx);
}

void setPct(int pct) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    curPct = pct;
    bump();
    xSemaphoreGive(mtx);
}

const char* jsonStr(const cJSON* obj, const char* key) {
    const cJSON* it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(it) && it->valuestring ? it->valuestring : "";
}

bool fetchManifest(bool quiet) {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(15000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    if (!http.begin(client, MANIFEST_URL)) {
        if (!quiet) setStatus(i18n::pick("Couldn't reach update server", "Updateserver niet bereikbaar"), true);
        return false;
    }
    int code = http.GET();
    String body = code == 200 ? http.getString() : String();
    http.end();
    if (code != 200) {
        if (!quiet) {
            char err[64];
            snprintf(err, sizeof(err), i18n::pick("Update check failed (HTTP %d)", "Updatecontrole mislukt (HTTP %d)"), code);
            setStatus(err, true);
        }
        return false;
    }

    cJSON* root = cJSON_ParseWithOpts(body.c_str(), nullptr, true);
    if (!root) {
        if (!quiet) setStatus(i18n::pick("Invalid update manifest", "Ongeldige updategegevens"), true);
        return false;
    }
    const char* ver = jsonStr(root, "version");
    const cJSON* var = cJSON_GetObjectItemCaseSensitive(root, FW_VARIANT);
    const char* url = var ? jsonStr(var, "url") : "";
    const char* sha = var ? jsonStr(var, "sha256") : "";
    const cJSON* jsize = var ? cJSON_GetObjectItemCaseSensitive(var, "size") : nullptr;
    size_t sz = cJSON_IsNumber(jsize) && jsize->valuedouble > 0 ? (size_t)jsize->valuedouble : 0;

    bool newer = *ver && *url && strlen(sha) == 64 && sz > 0 && isNewer(ver, FW_VERSION);
    xSemaphoreTake(mtx, portMAX_DELAY);
    available = newer;
    strlcpy(remoteVer, ver, sizeof(remoteVer));
    strlcpy(remoteUrl, url, sizeof(remoteUrl));
    strlcpy(remoteSha, sha, sizeof(remoteSha));
    remoteSize = sz;
    bump();
    xSemaphoreGive(mtx);
    cJSON_Delete(root);

    if (newer) {
        char msg[64];
        snprintf(msg, sizeof(msg), i18n::pick("Update v%s available", "Update v%s beschikbaar"), ver);
        setStatus(msg);
    } else if (!quiet) {
        char msg[64];
        snprintf(msg, sizeof(msg), i18n::pick("Up to date (v%s)", "Bijgewerkt (v%s)"), FW_VERSION);
        setStatus(msg);
    }
    return true;
}

// Downloads the whole image into PSRAM, checks its SHA-256, and only then erases and writes the OTA slot.
// Erasing a 2.6 MB slot takes seconds; doing that in the middle of the download left the connection idle.
// A bad or interrupted download therefore never touches the running firmware's flash.
void doInstall() {
    if (metrics::view().state == metrics::State::Running) {
        setStatus(i18n::pick("Stop recording before updating", "Stop de opname voor de update"), true);
        return;
    }
    int bat = metrics::view().battery;
    if (bat >= 0 && bat < MIN_BATTERY_PCT) {
        setStatus(i18n::pick("Charge battery above 20% to update", "Laad de accu op tot boven 20% voor de update"), true);
        return;
    }

    char url[192], expectSha[65], ver[24];
    size_t expectSize = 0;
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(url, remoteUrl, sizeof(url));
    strlcpy(expectSha, remoteSha, sizeof(expectSha));
    strlcpy(ver, remoteVer, sizeof(ver));
    expectSize = remoteSize;
    curPct = 0;
    bump();
    xSemaphoreGive(mtx);

    if (!url[0] || !expectSize) {
        if (!fetchManifest(false)) return;
        xSemaphoreTake(mtx, portMAX_DELAY);
        bool ok = available;
        strlcpy(url, remoteUrl, sizeof(url));
        strlcpy(expectSha, remoteSha, sizeof(expectSha));
        strlcpy(ver, remoteVer, sizeof(ver));
        expectSize = remoteSize;
        xSemaphoreGive(mtx);
        if (!ok) return;
    }

    char msg[64];
    snprintf(msg, sizeof(msg), i18n::pick("Downloading v%s...", "v%s downloaden..."), ver);
    setStatus(msg);

    WiFiClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(30000);
    HTTPClient http;
    http.setTimeout(30000);
    http.setConnectTimeout(20000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    // The manifest request is tiny and can succeed while the firmware connection dies or stalls
    // part way. Try the whole download more than once before reporting a failure.
    uint32_t t0 = millis();
    uint8_t* image = nullptr;
    size_t total = 0;
    size_t written = 0;
    int code = -1;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        if (attempt > 1) {
            http.end();
            client.stop();
            heap_caps_free(image);
            image = nullptr;
            written = 0;
            vTaskDelay(pdMS_TO_TICKS(1500));
            setStatus(i18n::pick("Download interrupted - retrying...", "Download onderbroken - opnieuw proberen..."));
        }
        if (!http.begin(client, url)) continue;
        Serial.printf("[ota] connect attempt %d, wifi %d, rssi %d dBm, largest block %u\n", attempt,
                      (int)WiFi.status(), WiFi.RSSI(),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        code = http.GET();
        if (code != 200) {
            Serial.printf("[ota] connect attempt %d returned %d\n", attempt, code);
            continue;
        }
        int contentLen = http.getSize();
        total = contentLen > 0 ? (size_t)contentLen : expectSize;
        if (expectSize > 0 && contentLen > 0 && (size_t)contentLen != expectSize) {
            http.end();
            setStatus(i18n::pick("Firmware size mismatch", "Onjuiste firmwaregrootte"), true);
            return;
        }
        if (total == 0) {
            http.end();
            setStatus(i18n::pick("Empty firmware download", "Lege firmwaredownload"), true);
            return;
        }
        image = (uint8_t*)heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!image) {
            http.end();
            setStatus(i18n::pick("Not enough memory for the update", "Onvoldoende geheugen voor de update"), true);
            return;
        }
        Serial.printf("[ota] response %u bytes after %lu ms\n", (unsigned)total, (unsigned long)(millis() - t0));
        auto* stream = http.getStreamPtr();
        uint32_t lastReadMs = millis();
        int lastPct = -1;
        while (written < total) {
            if (!http.connected() && !stream->available()) break;
            int avail = stream->available();
            if (avail <= 0) {
                if (millis() - lastReadMs > 8000) break;
                vTaskDelay(pdMS_TO_TICKS(5));
                continue;
            }
            size_t want = min((size_t)avail, total - written);
            int got = stream->readBytes(image + written, want);
            if (got <= 0) break;
            lastReadMs = millis();
            written += (size_t)got;
            int pct = (int)((uint64_t)written * 100 / total);
            if (pct != lastPct) {
                lastPct = pct;
                setPct(pct);
                if (pct % 10 == 0)
                    Serial.printf("[ota] %d%% (%u of %u bytes, %lu ms)\n", pct, (unsigned)written, (unsigned)total,
                                  (unsigned long)(millis() - t0));
            }
        }
        http.end();
        if (written == total && total > 0) break;
        Serial.printf("[ota] stopped at %u of %u bytes\n", (unsigned)written, (unsigned)total);
    }
    if (written != total) {
        heap_caps_free(image);
        if (code < 0) setStatus(i18n::pick("Couldn't connect to the update server. Try again.", "Updateserver onbereikbaar. Probeer het opnieuw."), true);
        else if (code != 200) {
            snprintf(msg, sizeof(msg), i18n::pick("Download failed (HTTP %d)", "Download mislukt (HTTP %d)"), code);
            setStatus(msg, true);
        } else setStatus(i18n::pick("Couldn't finish the download. Try again.", "Download niet voltooid. Probeer het opnieuw."), true);
        return;
    }

    uint8_t digest[32];
    mbedtls_sha256_context shaCtx;
    mbedtls_sha256_init(&shaCtx);
    mbedtls_sha256_starts(&shaCtx, 0);
    mbedtls_sha256_update(&shaCtx, image, total);
    mbedtls_sha256_finish(&shaCtx, digest);
    mbedtls_sha256_free(&shaCtx);

    char hex[65];
    for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (strcasecmp(hex, expectSha) != 0) {
        heap_caps_free(image);
        setStatus(i18n::pick("Firmware checksum mismatch", "Controlesom van firmware klopt niet"), true);
        return;
    }

    // The image is verified. From here on the OTA slot is erased and written.
    // Erasing and writing about 2.6 MB takes longer than the 5 s task watchdog, which reset the
    // OpenRowCoach mid-write and left the previous firmware running. Stretch the watchdog for this stretch only.
    setStatus(i18n::pick("Writing firmware...", "Firmware schrijven..."));
    setPct(0);
    writingFlash = true;
    vTaskDelay(pdMS_TO_TICKS(150));  // let the UI draw the static screen and stop redrawing before flash erase
    esp_task_wdt_config_t wdtSlow = {};
    wdtSlow.timeout_ms = 60000;
    wdtSlow.idle_core_mask = (1u << 0) | (1u << 1);
    wdtSlow.trigger_panic = true;
    esp_task_wdt_config_t wdtNormal = wdtSlow;
    wdtNormal.timeout_ms = 5000;
    esp_task_wdt_reconfigure(&wdtSlow);
    if (!Update.begin(total, U_FLASH)) {
        esp_task_wdt_reconfigure(&wdtNormal);
        writingFlash = false;
        heap_caps_free(image);
        setStatus(i18n::pick("Not enough OTA flash space", "Te weinig flashruimte voor de update"), true);
        return;
    }
    size_t done = 0;
    int flashPct = -1;
    unsigned chunks = 0;
    while (done < total) {
        size_t n = min((size_t)4096, total - done);
        if (Update.write(image + done, n) != n) {
            Update.abort();
            heap_caps_free(image);
            esp_task_wdt_reconfigure(&wdtNormal);
            writingFlash = false;
            setStatus(i18n::pick("Flash write failed", "Schrijven naar flash mislukt"), true);
            return;
        }
        done += n;
        if (++chunks % 16 == 0) vTaskDelay(1);  // let the idle tasks pet the watchdog between sectors
        int pct = (int)((uint64_t)done * 100 / total);
        if (pct != flashPct) {
            flashPct = pct;
            setPct(pct);
        }
    }
    heap_caps_free(image);
    esp_task_wdt_reconfigure(&wdtNormal);

    if (!Update.end(true)) {
        writingFlash = false;
        setStatus(i18n::pick("Failed to finalize firmware update", "Firmware-update afronden mislukt"), true);
        return;
    }

    setStatus(i18n::pick("Update installed - restarting...", "Update klaar - opnieuw starten..."));
    logger::flushAll(2000);
    vTaskDelay(pdMS_TO_TICKS(800));
    ESP.restart();
}

void workerTask(void*) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    JobKind k = job;
    curPct = 0;
    bump();
    xSemaphoreGive(mtx);

    {
        setStatus(k == JobKind::Install ? i18n::pick("Preparing Wi-Fi for update...", "Wi-Fi voorbereiden voor update...") : i18n::pick("Checking for updates...", "Updates zoeken..."));
        net::Transfer transfer("ota");
        if (!transfer) {
            setStatus(i18n::pick("Radio busy - try again", "Radio bezet - probeer opnieuw"), true);
        } else if (!transfer.ensureConnected()) {
            setStatus(i18n::pick("Couldn't connect to Wi-Fi", "Wi-Fi-verbinding mislukt"), true);
        } else if (k == JobKind::Check) {
            fetchManifest(false);
            oarcache::checkWhileConnected();  // independent of the Tab5 version and manifest
        } else if (k == JobKind::Install) {
            doInstall();
        }
    }

    xSemaphoreTake(mtx, portMAX_DELAY);
    job = JobKind::None;
    bump();
    xSemaphoreGive(mtx);
    vTaskDelete(nullptr);
}

bool startJob(JobKind k) {
    if (oarcache::view().busy) return false;
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    job = k;
    bump();
    xSemaphoreGive(mtx);
    BaseType_t ok = xTaskCreatePinnedToCore(workerTask, "ota", 10240, nullptr, 1, nullptr, 0);
    if (ok != pdPASS) {
        xSemaphoreTake(mtx, portMAX_DELAY);
        job = JobKind::None;
        bump();
        xSemaphoreGive(mtx);
        return false;
    }
    return true;
}

}  // namespace

void begin() {
    mtx = xSemaphoreCreateMutex();
    // Confirm the current OTA slot is healthy so the bootloader won't roll back.
    esp_ota_mark_app_valid_cancel_rollback();
    oarcache::begin();
}

const char* currentVersion() { return FW_VERSION; }

bool updateAvailable() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = available;
    xSemaphoreGive(mtx);
    return r;
}

void availableVersion(char* out, size_t len) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, remoteVer, len);
    xSemaphoreGive(mtx);
}

bool check() { return startJob(JobKind::Check); }

void checkWhileConnected() {
    if (!mtx || !net::connected()) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool running = job != JobKind::None;
    xSemaphoreGive(mtx);
    if (!running) {
        fetchManifest(true);
        oarcache::checkWhileConnected();
    }
}

bool install() { return startJob(JobKind::Install); }

bool busy() {
    if (!mtx) return false;
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = job != JobKind::None;
    xSemaphoreGive(mtx);
    return r;
}

bool installing() {
    if (!mtx) return false;
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = job == JobKind::Install;
    xSemaphoreGive(mtx);
    return r;
}

bool writing() { return writingFlash.load(); }

int progressPct() {
    if (!mtx) return 0;
    xSemaphoreTake(mtx, portMAX_DELAY);
    int r = curPct;
    xSemaphoreGive(mtx);
    return r;
}

uint32_t generation() { return gen; }

void status(char* out, size_t len, bool& isError) {
    if (!mtx) {
        if (len) out[0] = '\0';
        isError = false;
        return;
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, statusMsg, len);
    isError = statusErr;
    xSemaphoreGive(mtx);
}

}  // namespace ota
