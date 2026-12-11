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
#include <cstring>

#include "hr.h"
#include "logger.h"
#include "net.h"
#include "nvs_backup.h"
#include "recordings.h"
#include "settings.h"

namespace cloud {
namespace {

constexpr const char* NVS_NS = "cloud";
constexpr const char* DEFAULT_URL = "https://openrowcoach.com";
constexpr const char* BOUNDARY = "----M5TabRowingUpload7f3a";
constexpr int MAX_UPLOADED = 64;
constexpr size_t RAW_CHUNK = 49152;    // 48 KB raw CSV compresses to ~10-13 KB (fits inside one 16 KB TLS record)
constexpr size_t COMP_MAX = 15360;     // max compressed payload per HTTP POST (internal RAM)
constexpr size_t PLAIN_CHUNK = 8192;   // fallback uncompressed chunk size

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
TaskHandle_t taskHandle = nullptr;

char savedUrl[96] = "https://openrowcoach.com";
char savedEmail[96] = "";
char savedToken[128] = "";
int16_t uploaded[MAX_UPLOADED];
int uploadedCount = 0;

JobKind job = JobKind::None;
char jobEmail[96] = "";
char jobCode[16] = "";
int jobNumber = -1;

bool isBusy = false;
int curUpload = -1;
int curPct = 0;
char statusMsg[96] = "";
bool statusErr = false;
uint32_t gen = 1;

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

bool ensureWifi() {
    if (net::connected()) return true;
    if (!net::hasStoredNetwork()) {
        setStatus("No saved Wi-Fi (Settings -> WIFI)", true);
        return false;
    }
    setStatus("Connecting Wi-Fi...");
    net::connect("", "", Serial);
    uint32_t t0 = millis();
    while (millis() - t0 < 20000) {
        if (net::connected()) return true;
        if (net::state() == net::State::Failed) break;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    setStatus("Wi-Fi connection failed", true);
    return false;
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
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(15000);
    NetworkClientSecure secClient;
    NetworkClient plainClient;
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
    if (!ensureWifi()) return;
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
    if (!ensureWifi()) return;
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

void doLogout() {
    char tok[128];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(tok, savedToken, sizeof(tok));
    savedToken[0] = '\0';
    saveCreds();
    bump();
    xSemaphoreGive(mtx);

    if (tok[0] && net::connected()) {
        String resp;
        postJson("/api/auth/logout", "{}", tok, resp);
    }
    setStatus("Signed out");
}

bool writeAll(Client& cl, const uint8_t* buf, size_t len) {
    size_t sent = 0;
    uint32_t lastProgress = millis();
    while (sent < len) {
        size_t chunk = std::min((size_t)1024, len - sent);
        size_t w = cl.write(buf + sent, chunk);
        if (w > 0) {
            sent += w;
            lastProgress = millis();
            vTaskDelay(1);
        } else {
            bool conn = cl.connected();
            if (!conn || millis() - lastProgress > 20000) {
                Serial.printf("[cloud] writeAll failed at %u/%u (connected=%d, dt=%lu)\n", (unsigned)sent,
                              (unsigned)len, conn ? 1 : 0, (unsigned long)(millis() - lastProgress));
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    return true;
}

void doUpload(int number) {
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

    if (!ensureWifi()) return;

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

    WiFi.setSleep(false);
    uint32_t tStart = millis();
    char msg[64];
    snprintf(msg, sizeof(msg), "Uploading S%04d...", number);
    setStatus(msg);
    Serial.printf("[cloud] uploading S%04d (%d files, %llu bytes, deflate) to %s\n", number, count,
                  (unsigned long long)totalFileBytes, baseUrl);

    uint8_t* rawBuf = (uint8_t*)heap_caps_malloc(RAW_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rawBuf) rawBuf = (uint8_t*)malloc(PLAIN_CHUNK);
    uint8_t* compBuf = (uint8_t*)malloc(COMP_MAX);
    tdefl_compressor* comp = (tdefl_compressor*)heap_caps_malloc(sizeof(tdefl_compressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rawBuf || !compBuf) {
        free(rawBuf);
        free(compBuf);
        free(comp);
        setStatus("Out of memory", true);
        return;
    }
    size_t rawCap = heap_caps_get_allocated_size(rawBuf);
    if (rawCap > RAW_CHUNK) rawCap = RAW_CHUNK;
    if (rawCap < PLAIN_CHUNK) rawCap = PLAIN_CHUNK;

    bool https = strncasecmp(baseUrl, "https://", 8) == 0;
    NetworkClientSecure secClient;
    NetworkClient plainClient;
    if (https) secClient.setInsecure();

    HTTPClient http;
    http.setReuse(true);
    http.setConnectTimeout(15000);
    http.setTimeout(30000);

    char authHdr[160];
    snprintf(authHdr, sizeof(authHdr), "Bearer %s", tok);

    uint64_t sentFiles = 0;
    uint64_t wireBytes = 0;
    int lastPct = -1;
    bool ok = true;
    int lastCode = 0;
    String lastResp;

    auto sendChunk = [&](const char* fname, size_t off, const uint8_t* data, size_t len, bool deflate) -> bool {
        char chunkUrl[220];
        snprintf(chunkUrl, sizeof(chunkUrl), "%s/api/upload/chunk?name=%s&offset=%u", baseUrl, fname, (unsigned)off);
        for (int attempt = 0; attempt < 3; attempt++) {
            if (attempt > 0) {
                Serial.printf("[cloud] retry %d for %s @ %u\n", attempt, fname, (unsigned)off);
                http.end();
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            bool began = https ? http.begin(secClient, chunkUrl) : http.begin(plainClient, chunkUrl);
            if (!began) continue;
            http.addHeader("Authorization", authHdr);
            http.addHeader("Content-Type", "application/octet-stream");
            http.addHeader("Content-Encoding", deflate ? "deflate" : "identity");
            lastCode = http.POST((uint8_t*)data, len);
            lastResp = lastCode > 0 ? http.getString() : "";
            if (lastCode == 200) {
                wireBytes += len;
                return true;
            }
            Serial.printf("[cloud] chunk %s @ %u -> HTTP %d (%s)\n", fname, (unsigned)off, lastCode, lastResp.c_str());
            if (lastCode == 401 || lastCode == 507 || lastCode == 400) break;
        }
        return false;
    };

    for (int i = 0; i < count && ok; i++) {
        File f = SD_MMC.open(paths[i], FILE_READ);
        if (!f) {
            setStatus("Could not open session file", true);
            ok = false;
            break;
        }
        size_t offset = 0;
        do {
            size_t n = sizes[i] > offset ? f.read(rawBuf, std::min(sizes[i] - offset, rawCap)) : 0;
            if (sizes[i] > 0 && n == 0) {
                ok = false;
                break;
            }
            bool compressed = false;
            size_t compLen = 0;
            if (comp && n >= 512) {
                DeflateOut dout{compBuf, COMP_MAX, 0, false};
                if (tdefl_init(comp, deflatePut, &dout, TDEFL_WRITE_ZLIB_HEADER | 32) == TDEFL_STATUS_OKAY &&
                    tdefl_compress_buffer(comp, rawBuf, n, TDEFL_FINISH) == TDEFL_STATUS_DONE && !dout.overflow &&
                    dout.len > 0 && dout.len < n) {
                    compLen = dout.len;
                    compressed = true;
                }
            }
            if (compressed) {
                if (!sendChunk(bases[i], offset, compBuf, (size_t)compLen, true)) {
                    ok = false;
                    break;
                }
            } else {
                // Fallback: send uncompressed in PLAIN_CHUNK slices.
                size_t sub = 0;
                do {
                    size_t sl = std::min(PLAIN_CHUNK, n - sub);
                    memcpy(compBuf, rawBuf + sub, sl);
                    if (!sendChunk(bases[i], offset + sub, compBuf, sl, false)) {
                        ok = false;
                        break;
                    }
                    sub += sl;
                } while (sub < n && ok);
                if (!ok) break;
            }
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

    if (!ok) {
        http.end();
        if (lastCode == 401) {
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

    // Finalize the session on the server.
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
    Serial.printf("[cloud] finish -> HTTP %d body: %s\n", httpCode, respBody.c_str());

    if (httpCode == 200 || httpCode == 202) {
        markUploaded(number);
        float dt = (millis() - tStart) / 1000.0f;
        Serial.printf("[cloud] S%04d done in %.1f s (%.0f KB/s raw, %llu -> %llu wire bytes)\n", number, dt,
                      dt > 0 ? (totalFileBytes / 1024.0f) / dt : 0.0f, (unsigned long long)totalFileBytes,
                      (unsigned long long)wireBytes);
        snprintf(msg, sizeof(msg), "Uploaded S%04d", number);
        setStatus(msg);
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
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        JobKind k;
        char em[96], cd[16];
        int num;
        xSemaphoreTake(mtx, portMAX_DELAY);
        k = job;
        strlcpy(em, jobEmail, sizeof(em));
        strlcpy(cd, jobCode, sizeof(cd));
        num = jobNumber;
        job = JobKind::None;
        isBusy = true;
        curUpload = (k == JobKind::Upload) ? num : -1;
        curPct = 0;
        bump();
        xSemaphoreGive(mtx);

        hr::setPaused(true);
        switch (k) {
            case JobKind::RequestCode: doRequestCode(em); break;
            case JobKind::VerifyCode: doVerifyCode(em, cd); break;
            case JobKind::Logout: doLogout(); break;
            case JobKind::Upload: doUpload(num); break;
            default: break;
        }
        hr::setPaused(false);

        xSemaphoreTake(mtx, portMAX_DELAY);
        isBusy = false;
        curUpload = -1;
        bump();
        xSemaphoreGive(mtx);
    }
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
    xTaskCreate(workerTask, "cloud", 16384, nullptr, 1, &taskHandle);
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
    if (isBusy || job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    job = JobKind::RequestCode;
    strlcpy(jobEmail, em, sizeof(jobEmail));
    xSemaphoreGive(mtx);
    xTaskNotifyGive(taskHandle);
    return true;
}

bool verifyCode(const char* em, const char* cd) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (isBusy || job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    job = JobKind::VerifyCode;
    strlcpy(jobEmail, em, sizeof(jobEmail));
    strlcpy(jobCode, cd, sizeof(jobCode));
    xSemaphoreGive(mtx);
    xTaskNotifyGive(taskHandle);
    return true;
}

bool logout() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (isBusy || job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    job = JobKind::Logout;
    xSemaphoreGive(mtx);
    xTaskNotifyGive(taskHandle);
    return true;
}

bool uploadSession(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (isBusy || job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    job = JobKind::Upload;
    jobNumber = number;
    xSemaphoreGive(mtx);
    xTaskNotifyGive(taskHandle);
    return true;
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
    bool r = isBusy || job != JobKind::None;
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
