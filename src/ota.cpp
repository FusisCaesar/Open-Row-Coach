#include "ota.h"
#include "i18n.h"

#include <Arduino.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/sha256.h>

#include <atomic>
#include <cstring>

#include "cloud.h"
#include "logger.h"
#include "map_job.h"
#include "metrics.h"
#include "net.h"
#include "oar_cache.h"
#include "oar_control.h"
#include "ota_version.h"
#include "nvs_backup.h"
#include "release_notes_data.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-dev"
#endif
#ifndef FW_VARIANT
#define FW_VARIANT "tab5"
#endif

namespace ota {
namespace {

constexpr const char* MANIFEST_URL = "https://fusiscaesar.github.io/Open-Row-Coach/ota.json";
constexpr const char* APP_URL = "https://fusiscaesar.github.io/Open-Row-Coach/firmware/" FW_VARIANT ".firmware.bin";

enum class JobKind : uint8_t { None, Check, Verify, Install, Reinstall, Rollback };
std::atomic<bool> previous{false};

SemaphoreHandle_t mtx = nullptr;
JobKind job = JobKind::None;
bool available = false;
char remoteVer[24] = "";
char remoteSha[65] = "";
size_t remoteSize = 0;
constexpr int NOTE_MAX = 6;
constexpr int NOTE_LEN = 92;
char noteEn[NOTE_MAX][NOTE_LEN];
char noteNl[NOTE_MAX][NOTE_LEN];
int noteEnN = 0, noteNlN = 0;
bool notesPending = false;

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

void loadNotes(const cJSON* arr, char dest[][NOTE_LEN], int& count) {
    count = 0;
    if (!cJSON_IsArray(arr)) return;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, arr) {
        if (count >= NOTE_MAX) break;
        if (!cJSON_IsString(item) || !item->valuestring || !item->valuestring[0]) continue;
        strlcpy(dest[count++], item->valuestring, NOTE_LEN);
    }
}

void copyNotes(const cJSON* root) {
    const cJSON* notes = cJSON_GetObjectItemCaseSensitive(root, "notes");
    if (!cJSON_IsObject(notes)) {
        noteEnN = noteNlN = 0;
        return;
    }
    loadNotes(cJSON_GetObjectItemCaseSensitive(notes, "en"), noteEn, noteEnN);
    loadNotes(cJSON_GetObjectItemCaseSensitive(notes, "nl"), noteNl, noteNlN);
}

int langNoteCount() {
    if (i18n::current() == Lang::Nl && noteNlN) return noteNlN;
    return noteEnN;
}

void langNote(int index, char* out, size_t len) {
    if (!out || !len) return;
    out[0] = '\0';
    const bool dutch = i18n::current() == Lang::Nl && noteNlN;
    int count = dutch ? noteNlN : noteEnN;
    if (index < 0 || index >= count) return;
    strlcpy(out, dutch ? noteNl[index] : noteEn[index], len);
}

// On the P4 we saw AES descriptor allocation fail with 4.4 KiB of
// DMA-capable internal RAM left, despite >40 KiB total internal free.
// Don't start another handshake in this state (even for a tiny manifest).
bool tlsHeadroom(bool quiet) {
    constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    if (heap_caps_get_free_size(caps) >= 8192 && heap_caps_get_largest_free_block(caps) >= 2048)
        return true;
    net::logMemory("OTA low DMA");
    if (!quiet) setStatus(i18n::pick("Low internal memory - restart and retry",
                                     "Te weinig intern geheugen - herstart en probeer opnieuw"), true);
    return false;
}

bool fetchManifest(bool quiet) {
    if (!tlsHeadroom(quiet)) return false;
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
    const auto* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot || strcmp(url, APP_URL) || !cJSON_IsNumber(jsize) ||
        !validManifest(ver, sha, jsize->valuedouble, slot->size)) {
        cJSON_Delete(root);
        if (!quiet) setStatus(i18n::pick("Invalid update manifest", "Ongeldige updategegevens"), true);
        return false;
    }

    bool newer = isNewer(ver, FW_VERSION);
    xSemaphoreTake(mtx, portMAX_DELAY);
    available = newer;
    strlcpy(remoteVer, ver, sizeof(remoteVer));
    strlcpy(remoteSha, sha, sizeof(remoteSha));
    remoteSize = (size_t)jsize->valuedouble;
    copyNotes(root);
    bump();
    xSemaphoreGive(mtx);
    cJSON_Delete(root);

    if (newer) {
        char msg[64];
        snprintf(msg, sizeof(msg), i18n::pick("Update v%s available", "Update v%s beschikbaar"), remoteVer);
        setStatus(msg);
    } else if (!quiet) {
        char msg[64];
        snprintf(msg, sizeof(msg), i18n::pick("Up to date (v%s)", "Bijgewerkt (v%s)"), FW_VERSION);
        setStatus(msg);
    }
    return true;
}

bool safeToWrite() {
    const auto v = metrics::view();
    bool recording = v.state == metrics::State::Running || logger::sessionOpen() || logger::closing();
    if (canWrite(recording, v.battery)) return true;
    if (recording) {
        setStatus(i18n::pick("Stop recording before updating", "Stop de opname voor de update"), true);
    } else {
        setStatus(i18n::pick("Charge battery above 20% to update", "Laad de accu op tot boven 20% voor de update"), true);
    }
    return false;
}

// The transfer (including TLS and Wi-Fi) ends before we erase any flash.
void download(uint8_t*& verified, size_t& length, bool testOnly) {
    if (testOnly && !fetchManifest(false)) return;
    char expectSha[65], ver[24];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(expectSha, remoteSha, sizeof(expectSha));
    strlcpy(ver, remoteVer, sizeof(ver));
    size_t total = remoteSize;
    bool allowed = available || testOnly;
    curPct = 0;
    bump();
    xSemaphoreGive(mtx);
    if (!allowed || !total) return;

    char msg[64];
    snprintf(msg, sizeof(msg), i18n::pick("Downloading v%s...", "v%s downloaden..."), ver);
    setStatus(msg);

    WiFiClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(20);
    HTTPClient http;
    http.setTimeout(30000);
    http.setConnectTimeout(20000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    // The manifest request is tiny and can succeed while the firmware connection dies or stalls
    // part way. Try the whole download more than once before reporting a failure.
    uint32_t t0 = millis();
    uint8_t* image = nullptr;
    size_t written = 0;
    int code = -1;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        if (attempt > 1) {
            http.end();
            client.stop();
            heap_caps_free(image);
            image = nullptr;
            written = 0;
            setPct(0);
            vTaskDelay(pdMS_TO_TICKS(1500));
            setStatus(i18n::pick("Download interrupted - retrying...", "Download onderbroken - opnieuw proberen..."));
        }
        code = -1;
        if (!tlsHeadroom(false)) return;
        if (!http.begin(client, APP_URL)) continue;
        net::logMemory("ota HTTPS");
        Serial.printf("[ota] connect attempt %d, wifi %d, rssi %d dBm, largest block %u\n", attempt,
                      (int)WiFi.status(), WiFi.RSSI(),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        code = http.GET();
        if (code != 200) {
            Serial.printf("[ota] connect attempt %d returned %d\n", attempt, code);
            continue;
        }
        int contentLen = http.getSize();
        if (contentLen != (int)total) {
            http.end();
            setStatus(i18n::pick("Firmware size mismatch", "Onjuiste firmwaregrootte"), true);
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
        while (stream && written < total && millis() - t0 < 180000) {
            if (!http.connected() && !stream->available()) break;
            int avail = stream->available();
            if (avail <= 0) {
                if (millis() - lastReadMs > 8000) break;
                vTaskDelay(pdMS_TO_TICKS(5));
                continue;
            }
            size_t want = min((size_t)4096, min((size_t)avail, total - written));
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
    if (!image || !completeDownload(code, written, total)) {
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
    bool ok = mbedtls_sha256_starts(&shaCtx, 0) == 0 &&
              mbedtls_sha256_update(&shaCtx, image, total) == 0 &&
              mbedtls_sha256_finish(&shaCtx, digest) == 0;
    mbedtls_sha256_free(&shaCtx);
    if (!ok) {
        heap_caps_free(image);
        setStatus(i18n::pick("Cannot verify firmware", "Firmwarecontrole mislukt"), true);
        return;
    }

    char hex[65];
    for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (strcasecmp(hex, expectSha) != 0) {
        heap_caps_free(image);
        setStatus(i18n::pick("Firmware checksum mismatch", "Controlesom van firmware klopt niet"), true);
        return;
    }

    verified = image;
    length = total;
}

void restart() {
    setStatus(i18n::pick("Firmware ready - restarting...", "Firmware klaar - opnieuw starten..."));
    logger::flushAll(2000);
    vTaskDelay(pdMS_TO_TICKS(800));
    ESP.restart();
}

void writeImage(uint8_t* image, size_t total) {
    if (!safeToWrite()) return;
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
        setStatus(i18n::pick("Not enough OTA flash space", "Te weinig flashruimte voor de update"), true);
        return;
    }
    previous = false;  // A partial write also invalidates the old slot.
    size_t done = 0;
    int flashPct = -1;
    unsigned chunks = 0;
    while (done < total) {
        size_t n = min((size_t)4096, total - done);
        if (Update.write(image + done, n) != n) {
            Update.abort();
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
    esp_task_wdt_reconfigure(&wdtNormal);

    if (!Update.end()) {
        writingFlash = false;
        setStatus(i18n::pick("Failed to finalize firmware update", "Firmware-update afronden mislukt"), true);
        return;
    }

    restart();
}

// A double-slot board can reinstall even when the server now advertises a
// different release. Verify the entire running app, never copy bootloader,
// partition table, NVS or the unused tail of the partition.
void reinstallLocal() {
    const auto* running = esp_ota_get_running_partition();
    const auto* other = esp_ota_get_next_update_partition(nullptr);
    if (!running || !other || running == other) {
        setStatus(i18n::pick("No second firmware slot", "Geen tweede firmwareplek"), true);
        return;
    }
    esp_partition_pos_t pos{running->address, running->size};
    esp_image_metadata_t info{};
    if (esp_image_verify(ESP_IMAGE_VERIFY, &pos, &info) != ESP_OK ||
        !info.image_len || info.image_len > other->size) {
        setStatus(i18n::pick("Cannot verify current firmware", "Huidige firmware niet te controleren"), true);
        return;
    }
    auto* image = (uint8_t*)heap_caps_malloc(info.image_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!image || esp_partition_read(running, 0, image, info.image_len) != ESP_OK)
        setStatus(i18n::pick("Cannot copy firmware", "Firmware kopieren mislukt"), true);
    else writeImage(image, info.image_len);
    heap_caps_free(image);
}

// Arduino's project_name/version identify the core, not this application.
// Reject empty, duplicate and failed slots, and check the app marker used by
// older OpenRowCoach releases too. Boot selection revalidates the whole image.
bool previousImage(const esp_partition_t* slot) {
    auto* running = esp_ota_get_running_partition();
    esp_app_desc_t here{}, there{};
    esp_ota_img_states_t state{};
    if (!running || !slot || slot == running || esp_ota_get_partition_description(running, &here) != ESP_OK ||
        esp_ota_get_partition_description(slot, &there) != ESP_OK ||
        !memcmp(here.app_elf_sha256, there.app_elf_sha256, sizeof(here.app_elf_sha256))) return false;
    if (esp_ota_get_state_partition(slot, &state) == ESP_OK &&
        (state == ESP_OTA_IMG_INVALID || state == ESP_OTA_IMG_ABORTED || state == ESP_OTA_IMG_PENDING_VERIFY))
        return false;
    esp_partition_pos_t pos{slot->address, slot->size};
    esp_image_metadata_t info{};
    if (esp_image_verify(ESP_IMAGE_VERIFY, &pos, &info) != ESP_OK) return false;
    constexpr std::string_view marker = MANIFEST_URL;
    char block[2048];
    for (size_t at = 0; at < info.image_len; at += sizeof(block) - marker.size() + 1) {
        size_t n = min(sizeof(block), size_t(info.image_len - at));
        if (esp_partition_read(slot, at, block, n) != ESP_OK) return false;
        if (std::string_view(block, n).find(marker) != std::string_view::npos) return true;
    }
    return false;
}

void selectPrevious() {
    const auto* slot = esp_ota_get_next_update_partition(nullptr);
    if (!previous || !previousImage(slot) || esp_ota_set_boot_partition(slot) != ESP_OK) {
        setStatus(i18n::pick("No valid previous firmware", "Geen geldige vorige firmware"), true);
        return;
    }
    restart();
}

void workerTask(void*) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    JobKind k = job;
    curPct = 0;
    bump();
    xSemaphoreGive(mtx);

    uint8_t* image = nullptr;
    size_t length = 0;
    if (k == JobKind::Reinstall || k == JobKind::Rollback) {
        setStatus(i18n::pick("Verifying firmware...", "Firmware controleren..."));
        if (safeToWrite()) {
            if (k == JobKind::Rollback) selectPrevious();
            else reinstallLocal();
        }
    } else {
        setStatus(k != JobKind::Check ? i18n::pick("Preparing Wi-Fi for update...", "Wi-Fi voorbereiden voor update...") : i18n::pick("Checking for updates...", "Updates zoeken..."));
        net::Transfer transfer("ota");
        if (!transfer) {
            setStatus(i18n::pick("Radio busy - try again", "Radio bezet - probeer opnieuw"), true);
        } else if (!transfer.ensureConnected()) {
            setStatus(i18n::pick("Couldn't connect to Wi-Fi", "Wi-Fi-verbinding mislukt"), true);
        } else if (k == JobKind::Check) {
            fetchManifest(false);
            if (tlsHeadroom(true)) oarcache::checkWhileConnected();
        } else {
            download(image, length, k == JobKind::Verify);
        }
    }
    if (image) {
        if (k == JobKind::Verify) setStatus(i18n::pick("Download verified - no flash write", "Download gecontroleerd - niets geschreven"));
        else writeImage(image, length);
        heap_caps_free(image);
    }

    xSemaphoreTake(mtx, portMAX_DELAY);
    job = JobKind::None;
    bump();
    xSemaphoreGive(mtx);
    vTaskDelete(nullptr);
}

bool startJob(JobKind k) {
    if (busy()) return false;
    if (oarcache::view().busy || oarctl::busy() || mapjob::busy() || cloud::busy() || net::setupActive() ||
        (k != JobKind::Check && net::transferring())) {
        setStatus(i18n::pick("Radio busy - try again", "Radio bezet - probeer opnieuw"), true);
        return false;
    }
    if (k != JobKind::Check && k != JobKind::Verify && !safeToWrite()) return false;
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
        setStatus(i18n::pick("Not enough memory for the update", "Onvoldoende geheugen voor de update"), true);
        return false;
    }
    return true;
}

}  // namespace

void begin() {
    mtx = xSemaphoreCreateMutex();
    // Confirm the current OTA slot is healthy so the bootloader won't roll back.
    esp_ota_mark_app_valid_cancel_rollback();
    previous = previousImage(esp_ota_get_next_update_partition(nullptr));
    Serial.printf("[ota] %s v%s, previous slot %s\n", FW_VARIANT, FW_VERSION, previous ? "ready" : "unavailable");
    if (strcmp(FW_VERSION, "0.0.0-dev") != 0) {
        Preferences prefs;
        prefs.begin("ota", true);
        char seen[24] = "";
        prefs.getString("seen", seen, sizeof(seen));
        prefs.end();
        notesPending = strcmp(seen, FW_VERSION) != 0;
    }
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

int noteCount() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    int count = langNoteCount();
    xSemaphoreGive(mtx);
    return count;
}

void note(int index, char* out, size_t len) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    langNote(index, out, len);
    xSemaphoreGive(mtx);
}

int installedNoteCount() { return RELEASE_NOTE_COUNT; }

void installedNote(int index, char* out, size_t len) {
    if (!out || !len) return;
    out[0] = '\0';
    if (index < 0 || index >= RELEASE_NOTE_COUNT) return;
    const char* const* lines = i18n::current() == Lang::Nl ? RELEASE_NOTES_NL : RELEASE_NOTES_EN;
    strlcpy(out, lines[index], len);
}

bool installedNotesPending() { return notesPending; }

void markNotesSeen() {
    notesPending = false;
    Preferences prefs;
    prefs.begin("ota", false);
    prefs.putString("seen", FW_VERSION);
    prefs.end();
    nvs_backup::markDirty();
}

bool check() { return startJob(JobKind::Check); }

void checkWhileConnected() {
    if (!mtx || !net::connected()) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool running = job != JobKind::None;
    xSemaphoreGive(mtx);
    if (!running) {
        fetchManifest(true);
        if (tlsHeadroom(true)) oarcache::checkWhileConnected();
    }
}

bool install() { return updateAvailable() && startJob(JobKind::Install); }
bool verifyDownload() { return startJob(JobKind::Verify); }
bool reinstall() { return startJob(JobKind::Reinstall); }
bool rollback() { return previous && startJob(JobKind::Rollback); }
bool hasPrevious() { return previous; }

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
    bool r = job == JobKind::Install || job == JobKind::Reinstall || job == JobKind::Rollback;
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
