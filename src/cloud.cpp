#include "cloud.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_attr.h>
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
#include "ota.h"
#include "recordings.h"
#include "rtclock.h"
#include "session_sync.h"
#include "settings.h"

namespace cloud {
namespace {

constexpr const char* NVS_NS = "cloud";
constexpr const char* DEFAULT_URL = "https://openrowcoach.com";
constexpr int MAX_UPLOADED = recordings::MAX_SESSIONS;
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

enum class JobKind : uint8_t { None, RequestCode, VerifyCode, Logout, Upload, Check, Batch };

// A radio driver restart can bypass normal error handling. In that case
// don't start the same operation unattended again on the following boot.
constexpr uint32_t CHECK_IN_PROGRESS = 0x53434b31;
__NOINIT_ATTR volatile uint32_t checkMarker;
bool interruptedCheck = false;
std::atomic<bool> checkCancelled{false};

SemaphoreHandle_t mtx = nullptr;

char savedUrl[96] = "https://openrowcoach.com";
char savedEmail[96] = "";
char savedToken[128] = "";
char savedOwner[OWNER_MAX + 1] = "";
int16_t uploaded[MAX_UPLOADED];
int uploadedCount = 0;
// Owned exclusively by the worker while a job is running. No live SD
// directory pointers survive a transition from startup to the dashboard.
session_sync::Check* checks = nullptr;
int checkCount = 0;
bool verified = false;
std::atomic<bool> stopping{false};

TeamContext* teams = nullptr;
int cachedTeamCount = 0;
bool contextLoaded = false;
UploadMeta savedMeta{};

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
    p.putString("owner", savedOwner);
    p.putString("token", savedToken);
    p.end();
    nvs_backup::markDirty();
}

void saveUploaded() {
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    if (uploadedCount) p.putBytes("done", uploaded, uploadedCount * sizeof(int16_t));
    else p.remove("done");
    p.end();
    nvs_backup::markDirty();
}

void saveMeta() {
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putBytes("meta", &savedMeta, sizeof(savedMeta));
    p.end();
    nvs_backup::markDirty();
}

void clearUploads() {
    verified = false;
    if (!uploadedCount) return;
    uploadedCount = 0;
    saveUploaded();
}

void markUploaded(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    for (int i = 0; i < checkCount; ++i)
        if (checks[i].number == number) checks[i].match = session_sync::Match::Uploaded;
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

// The server escapes non-ASCII characters, including accents in profile names.
const char* jsonString(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) ? item->valuestring : "";
}

bool jsonGetString(const String& body, const char* key, char* out, size_t outLen) {
    cJSON* obj = cJSON_Parse(body.c_str());
    strlcpy(out, jsonString(obj, key), outLen);
    cJSON_Delete(obj);
    return out[0] != '\0';
}

// FreeSans on the tablet is ASCII only. Fold Latin-1 accents, and ask for
// a local greeting rather than displaying an incomplete or garbled name.
void profileName(const char* utf8) {
    constexpr char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"
                             "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
    size_t n = 0;
    const auto* p = (const unsigned char*)utf8;
    while (*p && n < OWNER_MAX) {
        unsigned char ch = *p++;
        if (ch == 0xc3 && *p >= 0x80 && *p <= 0xbf) ch = latin[*p++ - 0x80];
        if (ch < 32 || ch > 126) {
            n = 0;
            break;
        }
        savedOwner[n++] = ch;
    }
    savedOwner[n] = '\0';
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

int requestJson(const char* path, const char* jsonBody, const char* bearer, String& respBody) {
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
    int code = jsonBody ? http.POST((uint8_t*)jsonBody, strlen(jsonBody)) : http.GET();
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
    int code = requestJson("/api/auth/request", body, nullptr, resp);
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
    int code = requestJson("/api/auth/verify", body, nullptr, resp);
    if (code == 200) {
        cJSON* obj = cJSON_Parse(resp.c_str());
        const char* tok = jsonString(obj, "token");
        if (tok[0] && strlen(tok) < sizeof(savedToken)) {
            xSemaphoreTake(mtx, portMAX_DELAY);
            if (strcasecmp(savedEmail, em)) clearUploads();
            strlcpy(savedEmail, em, sizeof(savedEmail));
            strlcpy(savedToken, tok, sizeof(savedToken));
            profileName(jsonString(cJSON_GetObjectItemCaseSensitive(obj, "user"), "name"));
            saveCreds();
            bump();
            xSemaphoreGive(mtx);
            setStatus("Signed in");
        } else {
            setStatus("Server did not return a token", true);
        }
        cJSON_Delete(obj);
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
    savedOwner[0] = '\0';
    clearUploads();
    saveCreds();
    bump();
    xSemaphoreGive(mtx);

    if (tok[0] && radioReady && net::connected()) {
        String resp;
        requestJson("/api/auth/logout", "{}", tok, resp);
    }
    setStatus("Signed out");
}

// Parse one object at a time: a large club's list can exceed the space
// available for a full cJSON tree. Never publish a partial list.
bool compareSessions(const char* p) {
    auto space = [&]() { p += strspn(p, " \t\r\n"); };
    space();
    if (*p++ != '[') return false;
    space();
    if (*p != ']') for (;;) {
        cJSON* row = cJSON_ParseWithOpts(p, &p, false);
        auto mine = cJSON_GetObjectItemCaseSensitive(row, "mine");
        auto stored = cJSON_GetObjectItemCaseSensitive(row, "stored");
        auto demo = cJSON_GetObjectItemCaseSensitive(row, "demo");
        const char* id = jsonString(row, "id");
        if (!*id || !cJSON_IsBool(mine) || !cJSON_IsBool(stored) || !cJSON_IsBool(demo)) {
            cJSON_Delete(row);
            return false;
        }
        if (cJSON_IsTrue(mine) && cJSON_IsTrue(stored) && !cJSON_IsTrue(demo)) {
            int number = session_sync::sessionNumber(id);
            uint32_t utc = rtclock::parseIsoUtc(jsonString(row, "started"));
            for (int i = 0; i < checkCount; ++i) checks[i].compare(number, utc);
        }
        cJSON_Delete(row);
        space();
        if (*p == ']') break;
        if (*p++ != ',') return false;
    }
    ++p;
    space();
    return !*p;
}

void doCheck() {
    setStatus("Checking the analysis app...");
    String body;
    // /api/sessions also serves demos to signed-out users. A stale token
    // must not make every session look like it needs uploading.
    int code = requestJson("/api/auth/me", nullptr, savedToken, body);
    cJSON* me = code == 200 ? cJSON_ParseWithOpts(body.c_str(), nullptr, true) : nullptr;
    auto user = cJSON_GetObjectItemCaseSensitive(me, "user");
    bool valid = user && !strcasecmp(jsonString(user, "email"), savedEmail);
    bool expired = code == 401 || cJSON_IsNull(user);
    cJSON_Delete(me);
    if (!valid) {
        setStatus(expired ? "Session expired. Sign in again in Settings." : "Couldn't verify your account.", true);
        return;
    }
    body = "";
    if (checkCancelled) return;
    if (requestJson("/api/sessions", nullptr, savedToken, body) != 200 || !compareSessions(body.c_str())) {
        setStatus("Couldn't check the analysis app. Please try again.", true);
        return;
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    int done = 0;
    bool changed = false;
    for (int i = 0; i < checkCount; ++i) {
        if (checks[i].match != session_sync::Match::Uploaded) continue;
        if (done >= uploadedCount || uploaded[done] != checks[i].number) changed = true;
        uploaded[done++] = checks[i].number;
    }
    changed |= uploadedCount != done;
    uploadedCount = done;
    if (changed) saveUploaded();
    verified = true;
    xSemaphoreGive(mtx);

    if (!checkCancelled) {
        body = "";
        if (requestJson("/api/upload/context", nullptr, savedToken, body) == 200) {
            cJSON* root = cJSON_ParseWithOpts(body.c_str(), nullptr, true);
            cJSON* arr = cJSON_GetObjectItemCaseSensitive(root, "teams");
            if (cJSON_IsArray(arr)) {
                if (!teams) teams = (TeamContext*)heap_caps_calloc(MAX_TEAMS, sizeof(TeamContext), MALLOC_CAP_SPIRAM);
                if (teams) {
                    xSemaphoreTake(mtx, portMAX_DELAY);
                    cachedTeamCount = 0;
                    cJSON* item = nullptr;
                    cJSON_ArrayForEach(item, arr) {
                        if (cachedTeamCount >= MAX_TEAMS) break;
                        TeamContext& t = teams[cachedTeamCount];
                        t = TeamContext{};
                        cJSON* jid = cJSON_GetObjectItemCaseSensitive(item, "id");
                        cJSON* jcid = cJSON_GetObjectItemCaseSensitive(item, "club_id");
                        if (!cJSON_IsNumber(jid) || !cJSON_IsNumber(jcid)) continue;
                        t.id = jid->valueint;
                        t.clubId = jcid->valueint;
                        strlcpy(t.name, jsonString(item, "name"), sizeof(t.name));
                        strlcpy(t.clubName, jsonString(item, "club_name"), sizeof(t.clubName));
                        cJSON* jm = cJSON_GetObjectItemCaseSensitive(item, "members");
                        if (cJSON_IsArray(jm)) {
                            cJSON* m = nullptr;
                            cJSON_ArrayForEach(m, jm) {
                                if (t.memberCount >= MAX_TEAM_MEMBERS) break;
                                cJSON* mid = cJSON_GetObjectItemCaseSensitive(m, "id");
                                if (!cJSON_IsNumber(mid)) continue;
                                NamedItem& dst = t.members[t.memberCount++];
                                dst.id = mid->valueint;
                                strlcpy(dst.name, jsonString(m, "name"), sizeof(dst.name));
                                dst.extra[0] = '\0';
                            }
                        }
                        cJSON* jb = cJSON_GetObjectItemCaseSensitive(item, "boats");
                        if (cJSON_IsArray(jb)) {
                            cJSON* b = nullptr;
                            cJSON_ArrayForEach(b, jb) {
                                if (t.boatCount >= MAX_TEAM_BOATS) break;
                                cJSON* bid = cJSON_GetObjectItemCaseSensitive(b, "id");
                                if (!cJSON_IsNumber(bid)) continue;
                                NamedItem& dst = t.boats[t.boatCount++];
                                dst.id = bid->valueint;
                                strlcpy(dst.name, jsonString(b, "name"), sizeof(dst.name));
                                strlcpy(dst.extra, jsonString(b, "class"), sizeof(dst.extra));
                            }
                        }
                        cachedTeamCount++;
                    }
                    contextLoaded = true;
                    // Validate saved team selection against the live list; default to first team if none saved.
                    bool found = false;
                    for (int i = 0; i < cachedTeamCount; ++i) {
                        if (teams[i].id == savedMeta.teamId && teams[i].clubId == savedMeta.clubId) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        if (cachedTeamCount > 0) {
                            savedMeta = UploadMeta{};
                            savedMeta.clubId = teams[0].clubId;
                            savedMeta.teamId = teams[0].id;
                        } else {
                            savedMeta = UploadMeta{};
                        }
                        saveMeta();
                    }
                    bump();
                    xSemaphoreGive(mtx);
                }
            }
            cJSON_Delete(root);
        }
        if (!checkCancelled) ota::checkWhileConnected();
    }
    setStatus("Session check complete");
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
    body += "]";
    UploadMeta meta = uploadMeta();
    if (meta.clubId > 0) {
        body += ",\"club_id\":";
        body += String(meta.clubId);
        if (meta.teamId > 0) {
            body += ",\"team_id\":";
            body += String(meta.teamId);
            body += ",\"visibility\":\"team\"";
        }
        if (meta.boatId > 0) {
            body += ",\"boat_id\":";
            body += String(meta.boatId);
        }
        if (meta.crewCount > 0) {
            body += ",\"crew\":[";
            for (int i = 0; i < meta.crewCount && i < MAX_CREW_SELECT; ++i) {
                if (i > 0) body += ",";
                body += String(meta.crewIds[i]);
            }
            body += "]";
        }
    }
    body += "}";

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

void doBatch(net::Transfer& transfer) {
    for (int i = 0; i < checkCount; ++i) {
        auto& item = checks[i];
        if (item.number < 0 || item.match != session_sync::Match::Missing) continue;
        if (stopping) {
            setStatus("Upload stopped");
            return;
        }
        xSemaphoreTake(mtx, portMAX_DELAY);
        curUpload = item.number;
        curPct = 0;
        bump();
        xSemaphoreGive(mtx);
        doUpload(item.number, transfer);
        if (item.match != session_sync::Match::Uploaded) {
            verified = false;  // recheck before retrying an unconfirmed finish
            return;
        }
    }
    setStatus("Upload complete");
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
    if (k == JobKind::Check) checkMarker = CHECK_IN_PROGRESS;
    {
        setStatus("Preparing Wi-Fi...");
        net::Transfer transfer("cloud");
        if (k == JobKind::Logout) {
            doLogout((bool)transfer);
        } else if (!transfer) {
            setStatus("Radio busy - try again", true);
        } else if (!transfer.ensureConnected(k == JobKind::Check ? &checkCancelled : nullptr)) {
            if (k == JobKind::Check && checkCancelled) setStatus("Session check skipped");
            else setStatus("Wi-Fi connection failed - check Settings", true);
        } else {
            switch (k) {
                case JobKind::RequestCode: doRequestCode(jobEmail); break;
                case JobKind::VerifyCode: doVerifyCode(jobEmail, jobCode); break;
                case JobKind::Upload: doUpload(jobNumber, transfer); break;
                case JobKind::Check: doCheck(); break;
                case JobKind::Batch: doBatch(transfer); break;
                default: break;
            }
        }
    }
    if (k == JobKind::Check) checkMarker = 0;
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
    interruptedCheck = esp_reset_reason() != ESP_RST_POWERON && checkMarker == CHECK_IN_PROGRESS;
    checkMarker = 0;
    if (interruptedCheck) Serial.println("[cloud] interrupted startup check; leaving Wi-Fi off");
    mtx = xSemaphoreCreateMutex();
    Preferences p;
    if (p.begin(NVS_NS, true)) {
        String u = p.getString("url", DEFAULT_URL);
        if (u.length() > 0) strlcpy(savedUrl, u.c_str(), sizeof(savedUrl));
        String e = p.getString("email", "");
        strlcpy(savedEmail, e.c_str(), sizeof(savedEmail));
        String t = p.getString("token", "");
        strlcpy(savedToken, t.c_str(), sizeof(savedToken));
        if (savedToken[0]) strlcpy(savedOwner, p.getString("owner", "").c_str(), sizeof(savedOwner));
        size_t got = p.getBytes("done", uploaded, sizeof(uploaded));
        uploadedCount = (int)(got / sizeof(int16_t));
        if (p.getBytesLength("meta") == sizeof(savedMeta)) {
            p.getBytes("meta", &savedMeta, sizeof(savedMeta));
            if (savedMeta.crewCount < 0 || savedMeta.crewCount > MAX_CREW_SELECT) savedMeta.crewCount = 0;
        }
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

void ownerName(char* out, size_t len) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, savedOwner, len);
    xSemaphoreGive(mtx);
}

bool setOwnerName(const char* name) {
    if (!name || !*name || strlen(name) > OWNER_MAX) return false;
    xSemaphoreTake(mtx, portMAX_DELAY);
    Preferences p;
    bool ok = savedToken[0] && job == JobKind::None && p.begin(NVS_NS, false);
    if (ok) {
        ok = p.putString("owner", name) == strlen(name);
        p.end();
        if (ok) {
            strlcpy(savedOwner, name, sizeof(savedOwner));
            nvs_backup::markDirty();
            bump();
        }
    }
    xSemaphoreGive(mtx);
    return ok;
}

void serverUrl(char* out, size_t len) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(out, savedUrl, len);
    xSemaphoreGive(mtx);
}

void setServerUrl(const char* url) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return;
    }
    if (strcmp(savedUrl, url && url[0] ? url : DEFAULT_URL)) clearUploads();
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

bool sessionCheckInterrupted() { return interruptedCheck; }

void cancelCheck() { checkCancelled = true; }

bool checkSessions() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (!checks) checks = (session_sync::Check*)heap_caps_calloc(MAX_UPLOADED, sizeof(*checks), MALLOC_CAP_SPIRAM);
    if (!checks || !savedToken[0] || job != JobKind::None || logger::sessionOpen()) {
        xSemaphoreGive(mtx);
        return false;
    }
    verified = false;
    checkCancelled = false;
    checkCount = 0;
    recordings::Info info;
    for (int i = 0; recordings::get(i, info); ++i) {
        if (info.uploadable())
            checks[checkCount++] = {(int16_t)info.number, info.startUtc, session_sync::Match::Missing};
    }
    return startWorker(JobKind::Check);
}

static int countMatches(session_sync::Match match) {
    int count = 0;
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job == JobKind::None && verified)
        for (int i = 0; i < checkCount; ++i)
            if (checks[i].number >= 0 && checks[i].match == match) ++count;
    xSemaphoreGive(mtx);
    return count;
}

int pendingUploads() { return countMatches(session_sync::Match::Missing); }
int uploadConflicts() { return countMatches(session_sync::Match::Conflict); }

bool uploadPending() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None || !verified || logger::sessionOpen()) {
        xSemaphoreGive(mtx);
        return false;
    }
    stopping = false;
    return startWorker(JobKind::Batch);
}

void stopAfterCurrent() { stopping = true; }

void forgetSession(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job == JobKind::None) {
        for (int i = 0; i < checkCount; ++i)
            if (checks[i].number == number) checks[i].number = -1;
        for (int i = 0; i < uploadedCount; ++i) {
            if (uploaded[i] != number) continue;
            uploaded[i] = uploaded[--uploadedCount];
            saveUploaded();
            bump();
            break;
        }
    }
    xSemaphoreGive(mtx);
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

int teamCount() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    int r = cachedTeamCount;
    xSemaphoreGive(mtx);
    return r;
}

bool getTeam(int index, TeamContext& out) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool ok = teams && index >= 0 && index < cachedTeamCount;
    if (ok) out = teams[index];
    xSemaphoreGive(mtx);
    return ok;
}

bool hasContext() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool r = contextLoaded;
    xSemaphoreGive(mtx);
    return r;
}

UploadMeta uploadMeta() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    UploadMeta m = savedMeta;
    xSemaphoreGive(mtx);
    return m;
}

void setUploadMeta(const UploadMeta& meta) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    savedMeta = meta;
    if (savedMeta.crewCount < 0) savedMeta.crewCount = 0;
    if (savedMeta.crewCount > MAX_CREW_SELECT) savedMeta.crewCount = MAX_CREW_SELECT;
    saveMeta();
    bump();
    xSemaphoreGive(mtx);
}

}  // namespace cloud
