#include "cloud.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <miniz.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "logger.h"
#include "net.h"
#include "nvs_backup.h"
#include "recordings.h"
#include "settings.h"

namespace cloud {
namespace {

constexpr const char* NVS_NS = "cloud";
constexpr const char* DEFAULT_URL = "https://openrowcoach.com";
constexpr int MAX_UPLOADED = 64;
constexpr size_t RAW_CHUNK = 49152;
constexpr size_t COMP_MAX = 15360;  // keep each POST below one TLS record
constexpr size_t PLAIN_CHUNK = 8192;

struct DeflateOut {
    uint8_t* dst;
    size_t cap;
    size_t len;
    bool overflow;
};

mz_bool deflatePut(const void* buf, int len, void* user) {
    DeflateOut* o = (DeflateOut*)user;
    if (len <= 0) return MZ_TRUE;
    if (o->len + (size_t)len > o->cap) {
        o->overflow = true;
        return MZ_FALSE;
    }
    memcpy(o->dst + o->len, buf, (size_t)len);
    o->len += (size_t)len;
    return MZ_TRUE;
}

enum class JobKind : uint8_t { None, RequestCode, VerifyCode, Logout, Upload };

SemaphoreHandle_t mtx = nullptr;

char savedUrl[96] = "https://openrowcoach.com";
char savedEmail[96] = "";
char savedToken[128] = "";
int16_t uploaded[MAX_UPLOADED];
int uploadedCount = 0;

JobKind job = JobKind::None;
char jobEmail[96] = "";
char jobCode[16] = "";
int jobNumber = -1;

int curUpload = -1;
int curPct = 0;
char statusMsg[96] = "";
bool statusErr = false;
std::atomic<uint32_t> gen{1};

void bump() { gen++; }

void setStatus(const char* msg, bool err = false) {
    Serial.printf("[cloud] %s%s\n", err ? "ERROR: " : "", msg);
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(statusMsg, msg, sizeof(statusMsg));
    statusErr = err;
    bump();
    xSemaphoreGive(mtx);
}

void saveCreds() {
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putString("url", savedUrl);
    p.putString("email", savedEmail);
    p.putString("token", savedToken);
    p.end();
    nvs_backup::markDirty();
}

void saveUploaded() {
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putBytes("done", uploaded, uploadedCount * sizeof(int16_t));
    p.end();
    nvs_backup::markDirty();
}

void markUploaded(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool found = false;
    for (int i = 0; i < uploadedCount; i++) {
        if (uploaded[i] == number) {
            found = true;
            break;
        }
    }
    if (!found) {
        if (uploadedCount >= MAX_UPLOADED) {
            memmove(uploaded, uploaded + 1, (MAX_UPLOADED - 1) * sizeof(int16_t));
            uploadedCount = MAX_UPLOADED - 1;
        }
        uploaded[uploadedCount++] = (int16_t)number;
        saveUploaded();
        bump();
    }
    xSemaphoreGive(mtx);
}

// Extract a simple JSON string value for `key`, e.g. "token":"abc" or "error":"msg".
bool jsonGetString(const String& body, const char* key, char* out, size_t outLen) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    int idx = body.indexOf(pat);
    if (idx < 0) return false;
    idx = body.indexOf(':', idx + strlen(pat));
    if (idx < 0) return false;
    int q1 = body.indexOf('"', idx + 1);
    if (q1 < 0) return false;
    size_t k = 0;
    for (int i = q1 + 1; i < (int)body.length() && k + 1 < outLen; i++) {
        char ch = body[i];
        if (ch == '\\' && i + 1 < (int)body.length()) {
            out[k++] = body[++i];
        } else if (ch == '"') {
            out[k] = '\0';
            return true;
        } else {
            out[k++] = ch;
        }
    }
    out[k] = '\0';
    return k > 0;
}

void jsonEscape(const char* in, char* out, size_t outLen) {
    size_t k = 0;
    for (const char* p = in; *p && k + 2 < outLen; p++) {
        if (*p == '"' || *p == '\\') out[k++] = '\\';
        out[k++] = *p;
    }
    out[k] = '\0';
}

bool parseUrl(const char* url, bool& https, char* host, size_t hostLen, uint16_t& port, char* basePath,
              size_t pathLen) {
    const char* p = url;
    if (strncasecmp(p, "https://", 8) == 0) {
        https = true;
        p += 8;
        port = 443;
    } else if (strncasecmp(p, "http://", 7) == 0) {
        https = false;
        p += 7;
        port = 80;
    } else {
        return false;
    }
    const char* slash = strchr(p, '/');
    const char* colon = strchr(p, ':');
    if (colon && (!slash || colon < slash)) {
        size_t hl = std::min((size_t)(colon - p), hostLen - 1);
        memcpy(host, p, hl);
        host[hl] = '\0';
        port = (uint16_t)atoi(colon + 1);
    } else {
        size_t hl = slash ? std::min((size_t)(slash - p), hostLen - 1) : std::min(strlen(p), hostLen - 1);
        memcpy(host, p, hl);
        host[hl] = '\0';
    }
    if (slash) {
        strlcpy(basePath, slash, pathLen);
        size_t bl = strlen(basePath);
        while (bl > 0 && basePath[bl - 1] == '/') basePath[--bl] = '\0';
    } else {
        basePath[0] = '\0';
    }
    return host[0] != '\0';
}

int postJson(const char* path, const char* jsonBody, const char* bearer, String& respBody) {
    char url[160];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(url, savedUrl, sizeof(url));
    xSemaphoreGive(mtx);
    size_t ul = strlen(url);
    while (ul > 0 && url[ul - 1] == '/') url[--ul] = '\0';
    strlcat(url, path, sizeof(url));

    bool https = strncasecmp(url, "https://", 8) == 0;
    NetworkClientSecure secClient;
    NetworkClient plainClient;
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(15000);
    bool ok = false;
    if (https) {
        secClient.setInsecure();
        ok = http.begin(secClient, url);
    } else {
        ok = http.begin(plainClient, url);
    }
    if (!ok) return -1;
    http.addHeader("Content-Type", "application/json");
    if (bearer && bearer[0]) {
        char auth[160];
        snprintf(auth, sizeof(auth), "Bearer %s", bearer);
        http.addHeader("Authorization", auth);
    }
    int code = http.POST((uint8_t*)jsonBody, strlen(jsonBody));
    if (code > 0) respBody = http.getString();
    http.end();
    return code;
}

void doRequestCode(const char* em) {
    setStatus("Sending login code...");
    char esc[128], body[180];
    jsonEscape(em, esc, sizeof(esc));
    const char* lang = settings::get().lang == 1 ? "nl" : "en";
    snprintf(body, sizeof(body), "{\"email\":\"%s\",\"lang\":\"%s\"}", esc, lang);

    String resp;
    int code = postJson("/api/auth/request", body, nullptr, resp);
    if (code == 200) {
        setStatus("Code sent - check your email");
    } else {
        char err[80];
        if (jsonGetString(resp, "error", err, sizeof(err))) setStatus(err, true);
        else {
            snprintf(err, sizeof(err), "Request failed (HTTP %d)", code);
            setStatus(err, true);
        }
    }
}

void doVerifyCode(const char* em, const char* cd) {
    setStatus("Signing in...");
    char escEm[128], escCd[32], body[220];
    jsonEscape(em, escEm, sizeof(escEm));
    jsonEscape(cd, escCd, sizeof(escCd));
    snprintf(body, sizeof(body), "{\"email\":\"%s\",\"code\":\"%s\",\"device\":true}", escEm, escCd);

    String resp;
    int code = postJson("/api/auth/verify", body, nullptr, resp);
    if (code == 200) {
        char tok[128] = "";
        if (jsonGetString(resp, "token", tok, sizeof(tok)) && tok[0]) {
            xSemaphoreTake(mtx, portMAX_DELAY);
            strlcpy(savedEmail, em, sizeof(savedEmail));
            strlcpy(savedToken, tok, sizeof(savedToken));
            saveCreds();
            bump();
            xSemaphoreGive(mtx);
            setStatus("Signed in");
        } else {
            setStatus("Server did not return a token", true);
        }
    } else {
        char err[80];
        if (jsonGetString(resp, "error", err, sizeof(err))) setStatus(err, true);
        else {
            snprintf(err, sizeof(err), "Sign in failed (HTTP %d)", code);
            setStatus(err, true);
        }
    }
}

void doLogout(bool radioReady) {
    char tok[128];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(tok, savedToken, sizeof(tok));
    savedToken[0] = '\0';
    saveCreds();
    bump();
    xSemaphoreGive(mtx);

    if (tok[0] && radioReady && net::connected()) {
        String resp;
        postJson("/api/auth/logout", "{}", tok, resp);
    }
    setStatus("Signed out");
}

void doUpload(int number, net::Transfer& transfer) {
    if (logger::sessionOpen()) {
        setStatus("Stop recording before uploading", true);
        return;
    }
    char tok[128], baseUrl[96];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(tok, savedToken, sizeof(tok));
    strlcpy(baseUrl, savedUrl, sizeof(baseUrl));
    xSemaphoreGive(mtx);

    if (!tok[0]) {
        setStatus("Sign in under Settings -> ACCOUNT", true);
        return;
    }
    size_t bl = strlen(baseUrl);
    while (bl > 0 && baseUrl[bl - 1] == '/') baseUrl[--bl] = '\0';

    char paths[8][96];
    int count = recordings::listFiles(number, paths, 8);
    if (count <= 0) {
        setStatus("No files found for session", true);
        return;
    }

    size_t sizes[8];
    const char* bases[8];
    bool hasImu = false;
    uint64_t totalFileBytes = 0;

    for (int i = 0; i < count; i++) {
        File f = SD_MMC.open(paths[i], FILE_READ);
        if (!f) {
            setStatus("Could not open session file", true);
            return;
        }
        sizes[i] = f.size();
        f.close();

        const char* base = strrchr(paths[i], '/');
        bases[i] = base ? base + 1 : paths[i];
        size_t nlen = strlen(bases[i]);
        if (nlen >= 8 && strcasecmp(bases[i] + nlen - 8, "_imu.csv") == 0) hasImu = true;
        totalFileBytes += sizes[i];
    }
    if (!hasImu) {
        setStatus("Session has no _imu.csv to upload", true);
        return;
    }

    uint32_t tStart = millis();
    char msg[64];
    snprintf(msg, sizeof(msg), "Uploading S%04d...", number);
    setStatus(msg);
    Serial.printf("[cloud] uploading S%04d (%d files, %llu bytes, deflate) to %s\n", number, count,
                  (unsigned long long)totalFileBytes, baseUrl);

    uint8_t* rawBuf = (uint8_t*)heap_caps_malloc(RAW_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t* compBuf = (uint8_t*)heap_caps_malloc(COMP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    tdefl_compressor* comp = (tdefl_compressor*)heap_caps_malloc(sizeof(tdefl_compressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rawBuf || !compBuf) {
        free(rawBuf);
        free(compBuf);
        free(comp);
        setStatus("Out of memory", true);
        return;
    }
    bool https = strncasecmp(baseUrl, "https://", 8) == 0;
    NetworkClientSecure secClient;
    NetworkClient plainClient;
    if (https) secClient.setInsecure();

    HTTPClient http;
    http.setReuse(true);
    http.setConnectTimeout(15000);
    http.setTimeout(15000);

    char authHdr[160];
    snprintf(authHdr, sizeof(authHdr), "Bearer %s", tok);

    uint64_t sentFiles = 0;
    uint64_t wireBytes = 0;
    int lastPct = -1;
    bool ok = true;
    int lastCode = 0;
    String lastResp;
    uint32_t readMs = 0, deflateMs = 0, postMs = 0;
    unsigned chunks = 0, retries = 0;
    const char* localError = nullptr;

    auto sendChunk = [&](const char* fname, size_t off, const uint8_t* data, size_t len, bool deflate) -> bool {
        char chunkUrl[220];
        snprintf(chunkUrl, sizeof(chunkUrl), "%s/api/upload/chunk?name=%s&offset=%u", baseUrl, fname, (unsigned)off);
        for (int attempt = 0; attempt < 3; attempt++) {
            if (attempt > 0) {
                ++retries;
                Serial.printf("[cloud] retry %d for %s @ %u\n", attempt, fname, (unsigned)off);
                // end() alone can keep a stalled socket open. Replay only this
                // offset (the server overwrites it), never a finish request.
                http.end();
                if (https) secClient.stop();
                else plainClient.stop();
                vTaskDelay(pdMS_TO_TICKS(500 * attempt));
            }
            if (!transfer.ensureConnected()) {
                localError = "Wi-Fi lost; could not reconnect";
                return false;
            }
            lastResp = "";
            lastCode = -1;
            bool began = https ? http.begin(secClient, chunkUrl) : http.begin(plainClient, chunkUrl);
            if (!began) continue;
            http.addHeader("Authorization", authHdr);
            http.addHeader("Content-Type", "application/octet-stream");
            http.addHeader("Content-Encoding", deflate ? "deflate" : "identity");
            if (!len) http.addHeader("Content-Length", "0");
            uint32_t start = millis();
            lastCode = http.POST((uint8_t*)data, len);
            lastResp = lastCode > 0 ? http.getString() : "";
            postMs += millis() - start;
            if (lastCode == 200) {
                wireBytes += len;
                if (++chunks == 1 || chunks % 50 == 0) net::logMemory("upload");
                vTaskDelay(1);
                return true;
            }
            Serial.printf("[cloud] chunk %s @ %u -> HTTP %d (%s)\n", fname, (unsigned)off, lastCode, lastResp.c_str());
            if (lastCode > 0 && lastCode != 408 && lastCode != 429 && (lastCode < 500 || lastCode == 507)) break;
        }
        return false;
    };

    auto sleepMode = WiFi.getSleep();
    WiFi.setSleep(false);
    for (int i = 0; i < count && ok; i++) {
        File f = SD_MMC.open(paths[i], FILE_READ);
        if (!f) {
            localError = "Could not open session file";
            ok = false;
            break;
        }
        size_t offset = 0;
        do {
            uint32_t start = millis();
            size_t n = sizes[i] > offset ? f.read(rawBuf, std::min(sizes[i] - offset, RAW_CHUNK)) : 0;
            readMs += millis() - start;
            if (sizes[i] > 0 && !n) {
                localError = "SD read failed during upload";
                ok = false;
                break;
            }
            // Dense IMU data may not fit after compression. Halve the input
            // instead of sending six uncompressed requests for the whole block.
            size_t sub = 0;
            do {
                size_t raw = n - sub, compressed = 0;
                start = millis();
                while (comp && raw >= 512) {
                    DeflateOut dout{compBuf, COMP_MAX, 0, false};
                    if (tdefl_init(comp, deflatePut, &dout, TDEFL_WRITE_ZLIB_HEADER | 32) == TDEFL_STATUS_OKAY &&
                        tdefl_compress_buffer(comp, rawBuf + sub, raw, TDEFL_FINISH) == TDEFL_STATUS_DONE &&
                        !dout.overflow && dout.len && dout.len < raw) {
                        compressed = dout.len;
                        break;
                    }
                    if (raw <= PLAIN_CHUNK) break;
                    raw /= 2;
                    vTaskDelay(1);
                }
                deflateMs += millis() - start;
                if (!compressed) raw = std::min(PLAIN_CHUNK, n - sub);
                if (!sendChunk(bases[i], offset + sub, compressed ? compBuf : rawBuf + sub,
                               compressed ? compressed : raw, compressed != 0)) {
                    ok = false;
                    break;
                }
                sub += raw;
            } while (sub < n);
            if (!ok) break;
            offset += n;
            sentFiles += n;
            int pct = totalFileBytes > 0 ? (int)((sentFiles * 100ULL) / totalFileBytes) : 100;
            if (pct != lastPct) {
                lastPct = pct;
                xSemaphoreTake(mtx, portMAX_DELAY);
                curPct = pct;
                bump();
                xSemaphoreGive(mtx);
            }
        } while (offset < sizes[i]);
        f.close();
    }
    free(rawBuf);
    free(compBuf);
    free(comp);
    WiFi.setSleep(sleepMode);
    Serial.printf("[cloud] chunks=%u retries=%u SD=%lu deflate=%lu POST=%lu ms\n", chunks, retries,
                  (unsigned long)readMs, (unsigned long)deflateMs, (unsigned long)postMs);

    if (!ok) {
        http.end();
        if (localError) {
            setStatus(localError, true);
        } else if (lastCode == 401) {
            setStatus("Session expired - sign in again", true);
        } else {
            char err[80];
            if (jsonGetString(lastResp, "error", err, sizeof(err))) setStatus(err, true);
            else {
                snprintf(err, sizeof(err), "Upload failed (HTTP %d)", lastCode);
                setStatus(err, true);
            }
        }
        return;
    }

    // Only the chunk endpoint is idempotent: finish moves the staged files.
    if (!transfer.ensureConnected()) {
        setStatus("Wi-Fi lost before upload finish", true);
        return;
    }
    http.end();  // clear the last chunk's Content-Encoding and Content-Length
    uint32_t finishStart = millis();
    String body = "{\"files\":[";
    for (int i = 0; i < count; i++) {
        if (i > 0) body += ",";
        body += "\"";
        body += bases[i];
        body += "\"";
    }
    body += "]}";

    char finishUrl[160];
    snprintf(finishUrl, sizeof(finishUrl), "%s/api/upload/finish", baseUrl);
    http.setTimeout(60000);
    bool began = https ? http.begin(secClient, finishUrl) : http.begin(plainClient, finishUrl);
    int httpCode = -1;
    String respBody;
    if (began) {
        http.addHeader("Authorization", authHdr);
        http.addHeader("Content-Type", "application/json");
        httpCode = http.POST((uint8_t*)body.c_str(), body.length());
        if (httpCode > 0) respBody = http.getString();
    }
    http.end();
    Serial.printf("[cloud] finish -> HTTP %d in %lu ms\n", httpCode, (unsigned long)(millis() - finishStart));

    if (httpCode == 200 || httpCode == 202) {
        markUploaded(number);
        float dt = (millis() - tStart) / 1000.0f;
        Serial.printf("[cloud] S%04d done in %.1f s (%.0f KB/s raw, %llu -> %llu wire bytes)\n", number, dt,
                      dt > 0 ? (totalFileBytes / 1024.0f) / dt : 0.0f, (unsigned long long)totalFileBytes,
                      (unsigned long long)wireBytes);
        snprintf(msg, sizeof(msg), "Uploaded S%04d", number);
        setStatus(msg);
    } else if (httpCode < 0) {
        setStatus("Finish unconfirmed - check dashboard", true);
    } else if (httpCode == 401) {
        setStatus("Session expired - sign in again", true);
    } else {
        char err[80];
        if (jsonGetString(respBody, "error", err, sizeof(err))) setStatus(err, true);
        else {
            snprintf(err, sizeof(err), "Upload failed (HTTP %d)", httpCode);
            setStatus(err, true);
        }
    }
}

void workerTask(void*) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    JobKind k = job;
    curUpload = (k == JobKind::Upload) ? jobNumber : -1;
    curPct = 0;
    bump();
    xSemaphoreGive(mtx);

    // End the scope explicitly before deleting the task: vTaskDelete does
    // not run C++ destructors and the BLE pause must always be released.
    {
        setStatus("Preparing Wi-Fi...");
        net::Transfer transfer("cloud");
        if (k == JobKind::Logout) {
            doLogout((bool)transfer);
        } else if (!transfer) {
            setStatus("Radio busy - try again", true);
        } else if (!transfer.ensureConnected()) {
            setStatus("Wi-Fi connection failed - check Settings", true);
        } else {
            switch (k) {
                case JobKind::RequestCode: doRequestCode(jobEmail); break;
                case JobKind::VerifyCode: doVerifyCode(jobEmail, jobCode); break;
                case JobKind::Upload: doUpload(jobNumber, transfer); break;
                default: break;
            }
        }
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    job = JobKind::None;
    curUpload = -1;
    bump();
    xSemaphoreGive(mtx);
    vTaskDelete(nullptr);
}

// Caller holds mtx. Don't permanently reserve 16 KiB of internal RAM while
// the map picker needs TLS buffers. A nonempty job owns the arguments.
bool startWorker(JobKind kind) {
    job = kind;
    bool ok = xTaskCreatePinnedToCore(workerTask, "cloud", 16384, nullptr, 1, nullptr, 1) == pdPASS;
    if (!ok) job = JobKind::None;
    xSemaphoreGive(mtx);
    if (!ok) setStatus("Not enough RAM for cloud transfer", true);
    return ok;
}

}  // namespace

void begin() {
    mtx = xSemaphoreCreateMutex();
    Preferences p;
    if (p.begin(NVS_NS, true)) {
        String u = p.getString("url", DEFAULT_URL);
        if (u.length() > 0) strlcpy(savedUrl, u.c_str(), sizeof(savedUrl));
        String e = p.getString("email", "");
        strlcpy(savedEmail, e.c_str(), sizeof(savedEmail));
        String t = p.getString("token", "");
        strlcpy(savedToken, t.c_str(), sizeof(savedToken));
        size_t got = p.getBytes("done", uploaded, sizeof(uploaded));
        uploadedCount = (int)(got / sizeof(int16_t));
        p.end();
    }
}

bool isSignedIn() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = savedToken[0] != '\0';
    xSemaphoreGive(mtx);
    return r;
}

void email(char* out, size_t len) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, savedEmail, len);
    xSemaphoreGive(mtx);
}

void serverUrl(char* out, size_t len) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, savedUrl, len);
    xSemaphoreGive(mtx);
}

void setServerUrl(const char* url) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(savedUrl, url && url[0] ? url : DEFAULT_URL, sizeof(savedUrl));
    saveCreds();
    bump();
    xSemaphoreGive(mtx);
}

bool requestCode(const char* em) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    strlcpy(jobEmail, em, sizeof(jobEmail));
    return startWorker(JobKind::RequestCode);
}

bool verifyCode(const char* em, const char* cd) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    strlcpy(jobEmail, em, sizeof(jobEmail));
    strlcpy(jobCode, cd, sizeof(jobCode));
    return startWorker(JobKind::VerifyCode);
}

bool logout() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    return startWorker(JobKind::Logout);
}

bool uploadSession(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    jobNumber = number;
    return startWorker(JobKind::Upload);
}

bool isUploaded(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = false;
    for (int i = 0; i < uploadedCount; i++) {
        if (uploaded[i] == number) {
            r = true;
            break;
        }
    }
    xSemaphoreGive(mtx);
    return r;
}

bool busy() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = job != JobKind::None;
    xSemaphoreGive(mtx);
    return r;
}

int uploadingNumber() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    int r = curUpload;
    xSemaphoreGive(mtx);
    return r;
}

int progressPct() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    int r = curPct;
    xSemaphoreGive(mtx);
    return r;
}

uint32_t generation() { return gen; }

void status(char* out, size_t len, bool& isError) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, statusMsg, len);
    isError = statusErr;
    xSemaphoreGive(mtx);
}

}  // namespace cloud
