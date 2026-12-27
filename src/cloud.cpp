#include "cloud.h"
#include "i18n.h"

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
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <miniz.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>

#include "logger.h"
#include "metrics.h"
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

enum class JobKind : uint8_t { None, RequestCode, VerifyCode, Logout, Upload, Check, Batch, Strava, Auto, History, Manual };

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

struct TeamCache {
    TeamContext teams[MAX_TEAMS];
    TeamPicker picker;
};
TeamCache* teamCache = nullptr;
int cachedTeamCount = 0;
bool contextLoaded = false;
UploadMeta savedMeta{};

JobKind job = JobKind::None;
char jobEmail[96] = "";
char jobCode[16] = "";
int jobNumber = -1;

// The "cloud" namespace is backed up to SD; the installation ID, consent
// and pending IDs must never be copied by that backup.
char deviceId[33]{};
session_sync::StravaQueue queue;
uint32_t consentGeneration = 1;
StravaInfo strava;
char currentLink[33]{};
uint32_t qrStarted = 0;
bool processing = false;
unsigned nextItem = 0;
uint32_t nextAttempt = 0, backoff = 0;
std::atomic<bool> stravaCancelled{false};
char jobAction[12]{};
char jobLink[33]{};
session_sync::Pending jobPending;

using session_sync::StravaState;
using session_sync::StravaSession;
struct History {
    int count = 0;
    StravaSession rows[MAX_UPLOADED];

    StravaSession* find(int number, uint32_t started) {
        for (int i = 0; i < count; ++i)
            if (rows[i].number == number && rows[i].started == started) return &rows[i];
        return nullptr;
    }
};
// Immutable to readers until the complete replacement is ready. Only the UI
// snapshots the scanned card; the worker never walks the live recordings list.
History* history = nullptr;
History* jobHistory = nullptr;
StravaSession jobSession{};
bool historyChanged = false;

int curUpload = -1;
int curPct = 0;
char statusMsg[96] = "";
bool statusErr = false;
std::atomic<uint32_t> gen{1};

void bump() { gen++; }

void statusLocked(const char* msg, bool err = false) {
    strlcpy(statusMsg, msg, sizeof(statusMsg));
    statusErr = err;
    bump();
}

void setStatus(const char* msg, bool err = false) {
    Serial.printf("[cloud] %s%s\n", err ? "ERROR: " : "", msg);
    xSemaphoreTake(mtx, portMAX_DELAY);
    statusLocked(msg, err);
    xSemaphoreGive(mtx);
}

// Caller holds mtx. One NVS blob keeps the owner, consent and IDs atomic.
bool saveQueue() {
    Preferences p;
    bool ok = p.begin("strava", false);
    if (ok) {
        ok = queue.link[0] ? p.putBytes("queue", &queue, sizeof(queue)) == sizeof(queue)
                           : !p.getBytesLength("queue") || p.remove("queue");
        p.end();
    }
    if (!ok) statusLocked(i18n::pick("Could not save Strava settings or pending sessions", "Opslaan van Strava-instellingen of wachtrij mislukt"), true);
    return ok;
}

bool clearStrava() {
    ++consentGeneration;
    free(history);
    history = nullptr;
    historyChanged = false;
    strava = {};
    currentLink[0] = '\0';
    processing = false;
    nextItem = backoff = 0;
    if (queue.link[0]) {
        queue = {};
        return saveQueue();
    }
    return true;
}

void randomId(char (&id)[33]) {
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        id[2 * i] = hex[bytes[i] >> 4];
        id[2 * i + 1] = hex[bytes[i] & 15];
    }
    id[32] = '\0';
}

void loadQueue() {
    Preferences p;
    if (!p.begin("strava", false)) return;
    String id = p.getString("device", "");
    if (session_sync::validId(id.c_str())) strlcpy(deviceId, id.c_str(), sizeof(deviceId));
    else {
        randomId(deviceId);
        // Never silently fall back to account-wide legacy settings.
        if (p.putString("device", deviceId) != 32) deviceId[0] = '\0';
    }
    size_t size = p.getBytesLength("queue");
    bool loaded = size == sizeof(queue) && p.getBytes("queue", &queue, size) == size;
    p.end();
    if (loaded && savedToken[0] && queue.validFor(savedEmail, savedUrl)) {
        strlcpy(currentLink, queue.link, sizeof(currentLink));
        strava.linked = true;
        if (queue.count) strlcpy(strava.message, i18n::pick("Waiting for Wi-Fi", "Wachten op Wi-Fi"), sizeof(strava.message));
    } else if (size) {
        queue = {};
        saveQueue();
    }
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
    clearStrava();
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

// FreeSans is ASCII only. Fold Latin-1 accents, and ask for a local
// greeting rather than displaying an incomplete or garbled name.
void displayName(const char* utf8, char* out, size_t limit, bool keepAthleteId = false) {
    constexpr char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"
                             "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
    size_t n = 0;
    const auto* p = (const unsigned char*)utf8;
    while (*p && n < limit) {
        unsigned char ch = *p++;
        if (ch == 0xc3 && *p >= 0x80 && *p <= 0xbf) ch = latin[*p++ - 0x80];
        if (ch < 32 || ch > 126) {
            // Keep the identifying "(#123)" suffix even for names that the
            // display font cannot render, without splitting a UTF-8 sequence.
            if (keepAthleteId) {
                if ((ch & 0xc0) != 0x80) out[n++] = '?';
                continue;
            }
            n = 0;
            break;
        }
        out[n++] = ch;
    }
    out[n] = '\0';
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
        secClient.useBuiltinCACertBundle();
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
    setStatus(i18n::pick("Sending login code...", "Inlogcode versturen..."));
    char esc[128], body[180];
    jsonEscape(em, esc, sizeof(esc));
    const char* lang = settings::get().lang == 1 ? "nl" : "en";
    snprintf(body, sizeof(body), "{\"email\":\"%s\",\"lang\":\"%s\"}", esc, lang);

    String resp;
    int code = requestJson("/api/auth/request", body, nullptr, resp);
    if (code == 200) {
        setStatus(i18n::pick("Code sent - check your email", "Code verstuurd - controleer je e-mail"));
    } else {
        char err[80];
        if (jsonGetString(resp, "error", err, sizeof(err))) setStatus(err, true);
        else {
            snprintf(err, sizeof(err), i18n::pick("Request failed (HTTP %d)", "Verzoek mislukt (HTTP %d)"), code);
            setStatus(err, true);
        }
    }
}

void doVerifyCode(const char* em, const char* cd) {
    setStatus(i18n::pick("Signing in...", "Inloggen..."));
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
            if (strcmp(savedEmail, em)) clearUploads();
            strlcpy(savedEmail, em, sizeof(savedEmail));
            strlcpy(savedToken, tok, sizeof(savedToken));
            displayName(jsonString(cJSON_GetObjectItemCaseSensitive(obj, "user"), "name"), savedOwner, OWNER_MAX);
            saveCreds();
            bump();
            xSemaphoreGive(mtx);
            setStatus(i18n::pick("Signed in", "Ingelogd"));
        } else {
            setStatus(i18n::pick("Server did not return a token", "Geen token van de server ontvangen"), true);
        }
        cJSON_Delete(obj);
    } else {
        char err[80];
        if (jsonGetString(resp, "error", err, sizeof(err))) setStatus(err, true);
        else {
            snprintf(err, sizeof(err), i18n::pick("Sign in failed (HTTP %d)", "Inloggen mislukt (HTTP %d)"), code);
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
    setStatus(i18n::pick("Signed out", "Uitgelogd"));
}

// Parse one object at a time: a large club's list can exceed the space
// available for a full cJSON tree. Never publish a partial list.
bool readRows(const char*& p, bool (*visit)(const cJSON*)) {
    auto space = [&]() { p += strspn(p, " \t\r\n"); };
    space();
    if (*p++ != '[') return false;
    space();
    if (*p != ']') for (;;) {
        cJSON* row = cJSON_ParseWithOpts(p, &p, false);
        bool ok = cJSON_IsObject(row) && visit(row);
        cJSON_Delete(row);
        if (!ok) return false;
        space();
        if (*p == ']') break;
        if (*p++ != ',') return false;
    }
    ++p;
    space();
    return true;
}

bool compareSessions(const char* p) {
    return readRows(p, [](const cJSON* row) {
        auto mine = cJSON_GetObjectItemCaseSensitive(row, "mine");
        auto stored = cJSON_GetObjectItemCaseSensitive(row, "stored");
        auto demo = cJSON_GetObjectItemCaseSensitive(row, "demo");
        const char* id = jsonString(row, "id");
        if (!*id || !cJSON_IsBool(mine) || !cJSON_IsBool(stored) || !cJSON_IsBool(demo)) return false;
        if (cJSON_IsTrue(mine) && cJSON_IsTrue(stored) && !cJSON_IsTrue(demo)) {
            int number = session_sync::sessionNumber(id);
            uint32_t utc = rtclock::parseIsoUtc(jsonString(row, "started"));
            for (int i = 0; i < checkCount; ++i) checks[i].compare(number, utc);
        }
        return true;
    }) && !*p;
}

void doCheck() {
    setStatus(i18n::pick("Checking the analysis app...", "Analyse-app controleren..."));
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
        setStatus(expired ? i18n::pick("Session expired. Sign in again in Settings.", "Sessie verlopen. Log opnieuw in bij Instellingen.") : i18n::pick("Couldn't verify your account.", "Account controleren mislukt."), true);
        return;
    }
    body = "";
    if (checkCancelled) return;
    if (requestJson("/api/sessions", nullptr, savedToken, body) != 200 || !compareSessions(body.c_str())) {
        setStatus(i18n::pick("Couldn't check the analysis app. Please try again.", "Analyse-app niet bereikbaar. Probeer het opnieuw."), true);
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
                if (!teamCache) {
                    void* storage = heap_caps_malloc(sizeof(TeamCache), MALLOC_CAP_SPIRAM);
                    if (storage) teamCache = new (storage) TeamCache;
                }
                if (teamCache) {
                    auto& teams = teamCache->teams;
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
    setStatus(i18n::pick("Session check complete", "Sessiecontrole voltooid"));
}

bool doUpload(int number, net::Transfer& transfer, session_sync::Pending* staging = nullptr, bool manual = false) {
    if (logger::sessionOpen()) {
        setStatus(i18n::pick("Stop recording before uploading", "Stop de opname voor het uploaden"), true);
        return false;
    }
    char tok[128], baseUrl[96];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(tok, savedToken, sizeof(tok));
    strlcpy(baseUrl, savedUrl, sizeof(baseUrl));
    xSemaphoreGive(mtx);

    if (!tok[0]) {
        setStatus(i18n::pick("Sign in under Settings -> ACCOUNT", "Log in onder Instellingen -> ACCOUNT"), true);
        return false;
    }
    size_t bl = strlen(baseUrl);
    while (bl > 0 && baseUrl[bl - 1] == '/') baseUrl[--bl] = '\0';

    char paths[9][96];
    int count = recordings::listFiles(number, paths, 9);
    // Raw calibration data and a training's results are local to the card / USB export, not part
    // of the analysis service's session format.
    for (int i = count - 1; i >= 0; --i) {
        size_t len = strlen(paths[i]);
        bool local = (len >= 12 && !strcasecmp(paths[i] + len - 12, "_oardiag.csv")) ||
                     (len >= 13 && !strcasecmp(paths[i] + len - 13, "_training.csv"));
        if (local) {
            --count;
            if (i != count) strlcpy(paths[i], paths[count], sizeof(paths[i]));
        }
    }
    if (count <= 0) {
        setStatus(i18n::pick("No files found for session", "Geen bestanden voor deze sessie gevonden"), true);
        return false;
    }

    size_t sizes[9];
    const char* bases[9];
    bool hasImu = false;
    session_sync::RecordingFiles files{};
    bool matchingInfo = false;
    uint64_t totalFileBytes = 0;

    for (int i = 0; i < count; i++) {
        if (staging && stravaCancelled) return false;
        File f = SD_MMC.open(paths[i], FILE_READ);
        if (!f) {
            setStatus(i18n::pick("Could not open session file", "Sessiebestand openen mislukt"), true);
            return false;
        }
        sizes[i] = f.size();

        const char* base = strrchr(paths[i], '/');
        bases[i] = base ? base + 1 : paths[i];
        if (staging) {
            if (!files.add(bases[i], number) || !sizes[i]) {
                setStatus(i18n::pick("Strava: incomplete or mixed recording on SD", "Strava: onvolledige of gemengde opname op SD"), true);
                return false;
            }
            if (!strcmp(strrchr(bases[i], '_'), "_info.csv")) {
                char header[384];
                size_t n = f.read((uint8_t*)header, sizeof(header) - 1);
                header[n] = '\0';
                if (manual) {
                    const char* utc = strstr(header, "\nstart_utc,");
                    matchingInfo = utc && rtclock::parseIsoUtc(utc + 11) == jobSession.started &&
                                   session_sync::manualRecording({header, n}, staging->recording);
                } else matchingInfo = session_sync::matchesRecording({header, n}, staging->recording);
            }
        }
        f.close();
        size_t nlen = strlen(bases[i]);
        if (nlen >= 8 && strcasecmp(bases[i] + nlen - 8, "_imu.csv") == 0) hasImu = true;
        totalFileBytes += sizes[i];
    }
    if (staging && (!matchingInfo || !files.complete())) {
        setStatus(i18n::pick("Strava: recording does not match this SD card", "Strava: opname hoort niet bij deze SD-kaart"), true);
        return false;
    }
    if (!hasImu) {
        setStatus(i18n::pick("Session has no _imu.csv to upload", "Sessie heeft geen _imu.csv om te uploaden"), true);
        return false;
    }

    uint32_t tStart = millis();
    char msg[64];
    snprintf(msg, sizeof(msg), i18n::pick("Uploading S%04d...", "S%04d uploaden..."), number);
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
        setStatus(i18n::pick("Out of memory", "Onvoldoende geheugen"), true);
        return false;
    }
    bool https = strncasecmp(baseUrl, "https://", 8) == 0;
    NetworkClientSecure secClient;
    NetworkClient plainClient;
    if (https) secClient.useBuiltinCACertBundle();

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
        char chunkUrl[304];
        snprintf(chunkUrl, sizeof(chunkUrl), "%s/api/upload/chunk?name=%s&offset=%u%s%s", baseUrl, fname,
                 (unsigned)off, staging ? "&recording=" : "", staging ? staging->recording : "");
        for (int attempt = 0; attempt < 3; attempt++) {
            if (staging && stravaCancelled) return false;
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
            if (!transfer.ensureConnected(staging ? &stravaCancelled : nullptr)) {
                localError = i18n::pick("Wi-Fi lost; could not reconnect", "Wi-Fi verbroken; opnieuw verbinden mislukt");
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
        if (staging && stravaCancelled) {
            ok = false;
            break;
        }
        File f = SD_MMC.open(paths[i], FILE_READ);
        if (!f) {
            localError = i18n::pick("Could not open session file", "Sessiebestand openen mislukt");
            ok = false;
            break;
        }
        size_t offset = 0;
        do {
            if (staging && stravaCancelled) {
                ok = false;
                break;
            }
            uint32_t start = millis();
            size_t n = sizes[i] > offset ? f.read(rawBuf, std::min(sizes[i] - offset, RAW_CHUNK)) : 0;
            readMs += millis() - start;
            if (sizes[i] > 0 && !n) {
                localError = i18n::pick("SD read failed during upload", "SD-leesfout tijdens upload");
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
        if (staging && stravaCancelled) {
            setStatus(i18n::pick("Strava transfer deferred while recording", "Strava-overdracht uitgesteld tot na de opname"));
        } else if (localError) {
            setStatus(localError, true);
        } else if (lastCode == 401) {
            setStatus(i18n::pick("Session expired - sign in again", "Sessie verlopen - log opnieuw in"), true);
        } else {
            char err[80];
            if (jsonGetString(lastResp, "error", err, sizeof(err))) setStatus(err, true);
            else {
                snprintf(err, sizeof(err), i18n::pick("Upload failed (HTTP %d)", "Upload mislukt (HTTP %d)"), lastCode);
                setStatus(err, true);
            }
        }
        return false;
    }

    // Only the chunk endpoint is idempotent: finish moves the staged files.
    if (!transfer.ensureConnected(staging ? &stravaCancelled : nullptr)) {
        setStatus(i18n::pick("Wi-Fi lost before upload finish", "Wi-Fi verbroken voor einde upload"), true);
        return false;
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
    UploadMeta meta = staging ? UploadMeta{} : uploadMeta();
    if (staging) {
        body += ",\"strava_link\":\"";
        body += jobLink;
        body += "\",\"recording\":\"";
        body += staging->recording;
        body += "\"";
        if (manual) body += ",\"manual\":true";
        else {
            body += ",\"device\":\"";
            body += deviceId;
            body += "\"";
        }
    } else if (meta.clubId > 0) {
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
    http.setTimeout(staging ? 15000 : 60000);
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
        if (staging) {
            cJSON* receipt = cJSON_ParseWithOpts(respBody.c_str(), nullptr, true);
            bool queued = httpCode == 202 && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(receipt, "queued")) &&
                          session_sync::sessionNumber(jsonString(receipt, "id")) == number;
            cJSON_Delete(receipt);
            if (!queued) {
                setStatus(i18n::pick("Strava finish unconfirmed - check status", "Strava-upload niet bevestigd - controleer status"), true);
                return false;
            }
        }
        markUploaded(number);
        float dt = (millis() - tStart) / 1000.0f;
        Serial.printf("[cloud] S%04d done in %.1f s (%.0f KB/s raw, %llu -> %llu wire bytes)\n", number, dt,
                      dt > 0 ? (totalFileBytes / 1024.0f) / dt : 0.0f, (unsigned long long)totalFileBytes,
                      (unsigned long long)wireBytes);
        snprintf(msg, sizeof(msg), i18n::pick("Uploaded S%04d", "S%04d geupload"), number);
        setStatus(msg);
        return true;
    } else if (httpCode < 0) {
        setStatus(i18n::pick("Finish unconfirmed - check dashboard", "Upload niet bevestigd - controleer dashboard"), true);
    } else if (httpCode == 401) {
        setStatus(i18n::pick("Session expired - sign in again", "Sessie verlopen - log opnieuw in"), true);
    } else {
        if (staging && httpCode == 409) staging->conflict = 1;
        char err[80];
        if (jsonGetString(respBody, "error", err, sizeof(err))) setStatus(err, true);
        else {
            snprintf(err, sizeof(err), i18n::pick("Upload failed (HTTP %d)", "Upload mislukt (HTTP %d)"), httpCode);
            setStatus(err, true);
        }
    }
    return false;
}

int16_t batchPick[MAX_UPLOADED];
int batchPickN = 0;

bool inBatch(int number) {
    if (batchPickN <= 0) return true;
    for (int i = 0; i < batchPickN; ++i)
        if (batchPick[i] == number) return true;
    return false;
}

void doBatch(net::Transfer& transfer) {
    for (int i = 0; i < checkCount; ++i) {
        auto& item = checks[i];
        if (item.number < 0 || item.match != session_sync::Match::Missing || !inBatch(item.number)) continue;
        if (stopping) {
            setStatus(i18n::pick("Upload stopped", "Upload gestopt"));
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
    setStatus(i18n::pick("Upload complete", "Upload voltooid"));
}

// Called under mtx for authenticated status and history responses. Link
// replacement revokes old consent even when auto-upload is currently paused.
bool applyLink(const char* link, const char* athlete, bool active) {
    bool ok = !strcmp(currentLink, link) || clearStrava();
    if (queue.enabled && !active) {
        ++consentGeneration;
        queue.enabled = 0;
        processing = false;
        ok = saveQueue();
    }
    strlcpy(currentLink, link, sizeof(currentLink));
    strava.linked = *link;
    displayName(athlete, strava.athlete, sizeof(strava.athlete) - 1, true);
    if (strava.linked) strava.url[0] = '\0';
    return ok;
}

// Publish a complete, authenticated snapshot. A remote enable alone is never
// local consent. A remote pause keeps unsent sessions bound to the same link.
bool applyStrava(const cJSON* root, bool& known, bool& send) {
    const char* link = jsonString(root, "link");
    const char* url = jsonString(root, "url");
    const char* message = jsonString(root, "message");
    auto enabled = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    auto receipt = cJSON_GetObjectItemCaseSensitive(root, "known");
    std::string_view state = jsonString(root, "state");
    std::string_view action = jobAction;
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(root, "link")) ||
        (*link && !session_sync::validId(link)) || !cJSON_IsBool(enabled) || !cJSON_IsBool(receipt) ||
        session_sync::stravaState(state) == StravaState::Unknown ||
        (action == "start" && (strncmp(url, "https://", 8) || strlen(url) >= sizeof(strava.url)))) {
        setStatus(i18n::pick("Invalid Strava response", "Ongeldig antwoord van Strava"), true);
        return false;
    }

    xSemaphoreTake(mtx, portMAX_DELAY);
    bool active = cJSON_IsTrue(enabled);
    bool ok = applyLink(link, jsonString(root, "athlete"), active);
    if (action == "enable") {
        if (!active || !*link || strcmp(jobLink, link)) {
            statusLocked(i18n::pick("Check the athlete and enable again", "Controleer de sporter en schakel opnieuw in"), true);
            ok = false;
        } else {
            ++consentGeneration;
            strlcpy(queue.email, savedEmail, sizeof(queue.email));
            strlcpy(queue.server, savedUrl, sizeof(queue.server));
            strlcpy(queue.link, link, sizeof(queue.link));
            queue.enabled = 1;
            ok = saveQueue();
            if (!ok) queue.enabled = 0;
        }
    }
    if (action == "retry" && queue.canSend(link, active, false)) {
        bool changed = false;
        for (unsigned i = 0; i < queue.count; ++i) {
            changed |= queue.items[i].conflict != 0;
            queue.items[i].conflict = 0;
        }
        if (changed) ok = saveQueue();
    }
    strlcpy(strava.message, message, sizeof(strava.message));
    if (!strava.linked && action == "start") {
        strlcpy(strava.url, url, sizeof(strava.url));
        qrStarted = millis();
    }
    processing = active && queue.enabled && (state == "queued" || state == "processing");
    known = jobPending.number && cJSON_IsTrue(receipt) && !strcmp(jobLink, link);
    send = jobPending.number && !strcmp(jobLink, link) && queue.canSend(link, active, known);
    if (ok) {
        if (state == "error" || state == "review") statusLocked(message, true);
        else if (queue.enabled && queue.count && queue.nextReady(0) < 0)
            statusLocked(i18n::pick("Recording conflict. Check OpenRowCoach before retrying.", "Opnameconflict. Controleer eerst OpenRowCoach."), true);
        else if (queue.enabled && queue.count && !send && !known) statusLocked(i18n::pick("Waiting to send", "Wachten op verzending"));
        else statusLocked("");
    }
    xSemaphoreGive(mtx);
    return ok;
}

bool doStrava(net::Transfer& transfer) {
    if (stravaCancelled) return false;
    char path[48], body[128] = "{}";
    snprintf(path, sizeof(path), "/api/strava/%s", jobAction);
    std::string_view action = jobAction;
    if (action == "disconnect") snprintf(body, sizeof(body), "{\"link\":\"%s\"}", jobLink);
    else if (action != "start") {
        if (jobPending.number)
            snprintf(body, sizeof(body), "{\"device\":\"%s\",\"recording\":\"%s\"}", deviceId, jobPending.recording);
        else if (jobLink[0])
            snprintf(body, sizeof(body), "{\"device\":\"%s\",\"link\":\"%s\"}", deviceId, jobLink);
        else snprintf(body, sizeof(body), "{\"device\":\"%s\"}", deviceId);
    }
    String response;
    int code = requestJson(path, body, savedToken, response);
    if (code != 200) {
        char error[96];
        if (!jsonGetString(response, "error", error, sizeof(error)))
            snprintf(error, sizeof(error), i18n::pick("Strava request failed (HTTP %d)", "Strava-verzoek mislukt (HTTP %d)"), code);
        setStatus(error, true);
        return false;
    }
    cJSON* root = cJSON_ParseWithOpts(response.c_str(), nullptr, true);
    bool known = false, send = false;
    bool ok = applyStrava(root, known, send);
    cJSON_Delete(root);
    if (!ok || (!send && !known)) return ok;
    // Always check for a durable receipt first, including after an ambiguous
    // finish. The server owns the rest of the delivery once it has a job.
    if (send) {
        if (stravaCancelled || !logger::sdReady()) return false;
        xSemaphoreTake(mtx, portMAX_DELAY);
        curUpload = jobPending.number;
        strlcpy(strava.message, i18n::pick("Sending to OpenRowCoach", "Versturen naar OpenRowCoach"), sizeof(strava.message));
        bump();
        xSemaphoreGive(mtx);
        ok = doUpload(jobPending.number, transfer, &jobPending);
        if (!ok && !jobPending.conflict) return false;
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    for (unsigned i = 0; i < queue.count; ++i) {
        if (strcmp(queue.items[i].recording, jobPending.recording)) continue;
        if (jobPending.conflict) {
            // Do not replay a large rejected upload until the owner taps Retry.
            queue.items[i].conflict = 1;
        } else {
            queue.remove(i);
            nextItem = i;
        }
        if (!saveQueue()) ok = false;
        break;
    }
    if (send && ok) {
        processing = true;
        strlcpy(strava.message, i18n::pick("Processing on OpenRowCoach", "Verwerken op OpenRowCoach"), sizeof(strava.message));
    }
    if (ok) historyChanged = true;
    bump();
    xSemaphoreGive(mtx);
    return ok;
}

bool applyHistory(const String& response, bool manual) {
    // Parse the potentially large array one recording at a time. Leave an
    // empty array in the envelope so cJSON can validate the remaining fields.
    const char* p = strstr(response.c_str(), "\"sessions\"");
    if (!p) return false;
    p += strlen("\"sessions\"");
    p += strspn(p, " \t\r\n");
    if (*p++ != ':') return false;
    String envelope = response.substring(0, p - response.c_str());
    if (!readRows(p, [](const cJSON* row) {
        const char* sid = jsonString(row, "id");
        auto started = cJSON_GetObjectItemCaseSensitive(row, "started");
        auto state = session_sync::stravaState(jsonString(row, "state"));
        if (!*sid || !cJSON_IsNumber(started) || !(started->valuedouble >= 0 && started->valuedouble <= UINT32_MAX) ||
            started->valuedouble != (uint32_t)started->valuedouble || state == StravaState::Unknown ||
            !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(row, "message")) ||
            !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(row, "activity_id"))) return false;
        int number = session_sync::sessionNumber(sid);
        for (int i = 0; i < jobHistory->count; ++i) {
            auto& local = jobHistory->rows[i];
            if (number == local.number)
                local.compare(sid, (uint32_t)started->valuedouble, state, jsonString(row, "message"));
        }
        return true;
    })) return false;
    envelope += "[]";
    envelope += p;
    cJSON* root = cJSON_ParseWithOpts(envelope.c_str(), nullptr, true);
    const char* link = jsonString(root, "link");
    auto enabled = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(root, "link")) ||
        (*link && !session_sync::validId(link)) || !cJSON_IsBool(enabled) ||
        !cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(root, "sessions")) ||
        !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(root, "athlete"))) {
        cJSON_Delete(root);
        return false;
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    // /upload returns account-wide enabled, not this installation's consent.
    bool ok = applyLink(link, jsonString(root, "athlete"), manual || cJSON_IsTrue(enabled));
    if (manual) {
        auto* match = jobHistory->find(jobSession.number, jobSession.started);
        ok = ok && !strcmp(link, jobLink) && match && !strcmp(match->id, jobSession.id) &&
             match->state != StravaState::Idle && match->state != StravaState::Conflict;
    }
    if (ok) {
        std::swap(jobHistory, history);
        historyChanged = false;
        statusLocked("");
    }
    xSemaphoreGive(mtx);
    cJSON_Delete(root);
    return ok;
}

bool doHistory(bool manual) {
    if (stravaCancelled) return false;
    char body[224];
    if (manual) snprintf(body, sizeof(body), "{\"link\":\"%s\",\"ids\":[\"%s\"]}", jobLink, jobSession.id);
    else snprintf(body, sizeof(body), "{\"device\":\"%s\"}", deviceId);
    String response;
    int code = requestJson(manual ? "/api/strava/upload" : "/api/strava/history", body, savedToken, response);
    if (code != 200 && !(manual && code == 202)) {
        char error[96];
        if (!jsonGetString(response, "error", error, sizeof(error)))
            snprintf(error, sizeof(error), i18n::pick("Strava request failed (HTTP %d)", "Strava-verzoek mislukt (HTTP %d)"), code);
        setStatus(error, true);
        return false;
    }
    bool ok = applyHistory(response, manual);
    if (!ok) setStatus(i18n::pick("Could not confirm Strava history. Check status again.", "Strava-historie niet bevestigd. Controleer de status."), true);
    return ok;
}

bool doManual(net::Transfer& transfer) {
    if (jobSession.id[0]) return doHistory(true);
    if (!doUpload(jobSession.number, transfer, &jobPending, true)) return false;
    xSemaphoreTake(mtx, portMAX_DELAY);
    // A 202 is a durable queue receipt, not a Strava activity. Keep polling
    // the same history even when automatic uploads are off.
    auto* match = history->find(jobSession.number, jobSession.started);
    match->state = StravaState::Queued;
    statusLocked("");
    for (unsigned i = 0; i < queue.count; ++i) {
        if (strcmp(queue.items[i].recording, jobPending.recording)) continue;
        queue.remove(i);
        saveQueue();
        break;
    }
    xSemaphoreGive(mtx);
    return true;
}

void workerTask(void*) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    JobKind k = job;
    curUpload = (k == JobKind::Upload) ? jobNumber : -1;
    if (k == JobKind::Manual && !jobSession.id[0]) curUpload = jobSession.number;
    curPct = 0;
    bump();
    xSemaphoreGive(mtx);

    // End the scope explicitly before deleting the task: vTaskDelete does
    // not run C++ destructors and the BLE pause must always be released.
    bool historyJob = k == JobKind::History || k == JobKind::Manual;
    bool isStrava = k == JobKind::Strava || k == JobKind::Auto || historyJob;
    bool success = false;
    if (k == JobKind::Check || k == JobKind::Auto || historyJob) checkMarker = CHECK_IN_PROGRESS;
    {
        setStatus(i18n::pick("Preparing Wi-Fi...", "Wi-Fi voorbereiden..."));
        net::Transfer transfer("cloud");
        if (k == JobKind::Logout) {
            doLogout((bool)transfer);
        } else if (!transfer) {
            setStatus(i18n::pick("Radio busy - try again", "Radio bezet - probeer opnieuw"), true);
        } else if (!transfer.ensureConnected(isStrava ? &stravaCancelled :
                                             k == JobKind::Check ? &checkCancelled : nullptr)) {
            if (k == JobKind::Check && checkCancelled) setStatus(i18n::pick("Session check skipped", "Sessiecontrole overgeslagen"));
            else if (isStrava && stravaCancelled) setStatus(i18n::pick("Strava deferred while recording", "Strava uitgesteld tot na de opname"));
            else setStatus(i18n::pick("Wi-Fi connection failed - check Settings", "Wi-Fi-verbinding mislukt - controleer Instellingen"), true);
        } else {
            switch (k) {
                case JobKind::RequestCode: doRequestCode(jobEmail); break;
                case JobKind::VerifyCode: doVerifyCode(jobEmail, jobCode); break;
                case JobKind::Upload: doUpload(jobNumber, transfer); break;
                case JobKind::Check: doCheck(); break;
                case JobKind::Batch: doBatch(transfer); break;
                case JobKind::History: success = doHistory(false); break;
                case JobKind::Manual: success = doManual(transfer); break;
                case JobKind::Strava:
                case JobKind::Auto: success = doStrava(transfer); break;
                default: break;
            }
        }
    }
    if (k == JobKind::Check || k == JobKind::Auto || historyJob) checkMarker = 0;
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (historyJob) {
        free(jobHistory);
        jobHistory = nullptr;
        if (!success) {
            // Never offer a send based on a stale or unconfirmed response.
            free(history);
            history = nullptr;
            historyChanged = false;
        }
    } else if (isStrava) {
        if (success) backoff = 0;
        else backoff = backoff ? std::min<uint32_t>(backoff * 2, 300000) : 15000;
        nextAttempt = millis() + (backoff ? backoff : queue.count && queue.enabled ? 3000 : 15000);
        if (!success && queue.count && queue.enabled)
            strlcpy(strava.message, jobPending.conflict ? i18n::pick("Check OpenRowCoach before retrying", "Controleer eerst OpenRowCoach") :
                    i18n::pick("Waiting to retry over Wi-Fi", "Wachten op nieuwe poging via Wi-Fi"), sizeof(strava.message));
    }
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
    if (!ok) {
        job = JobKind::None;
        free(jobHistory);
        jobHistory = nullptr;
    }
    xSemaphoreGive(mtx);
    if (!ok) setStatus(i18n::pick("Not enough RAM for cloud transfer", "Te weinig geheugen voor cloudoverdracht"), true);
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
    loadQueue();
}

StravaInfo stravaInfo() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    StravaInfo info = strava;
    info.enabled = queue.enabled;
    info.pending = queue.count;
    xSemaphoreGive(mtx);
    return info;
}

bool stravaAction(const char* name) {
    std::string_view action = name ? name : "";
    bool needsLink = action == "enable" || action == "pause" || action == "disconnect" || action == "retry";
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None) {
        xSemaphoreGive(mtx);
        return false;
    }
    const char* error = nullptr;
    if (!needsLink && action != "start" && action != "status") error = i18n::pick("Unknown Strava action", "Onbekende Strava-actie");
    else if (!savedToken[0] || !savedEmail[0]) error = i18n::pick("Sign in before connecting Strava", "Log in voordat je Strava koppelt");
    else if (!deviceId[0] && action != "disconnect" && action != "pause") error = i18n::pick("Could not save device ID", "Apparaat-ID opslaan mislukt");
    else if (strncmp(savedUrl, "https://", 8)) error = i18n::pick("Strava requires an HTTPS server", "Strava vereist een HTTPS-server");
    else if (needsLink && !currentLink[0]) error = i18n::pick("Check the linked athlete first", "Controleer eerst de gekoppelde sporter");
    else if (action == "enable" && !strava.athlete[0]) error = i18n::pick("Check the linked athlete first", "Controleer eerst de gekoppelde sporter");
    else if (metrics::view().state == metrics::State::Running || logger::closing())
        error = i18n::pick("Stop recording before using Strava", "Stop de opname om Strava te gebruiken");
    if (error) {
        statusLocked(error, true);
        xSemaphoreGive(mtx);
        return false;
    }
    // A local pause must take effect even if the network is unavailable.
    if (action == "pause" || action == "disconnect") {
        ++consentGeneration;
        queue.enabled = 0;
        if (action == "disconnect") queue = {};
        processing = false;
        if (!saveQueue()) {
            xSemaphoreGive(mtx);
            return false;
        }
        if (action == "pause" && !deviceId[0]) {
            statusLocked(i18n::pick("Paused locally. Could not save device ID", "Lokaal gepauzeerd. Apparaat-ID niet opgeslagen"), true);
            xSemaphoreGive(mtx);
            return false;
        }
    }
    stravaCancelled = false;
    strlcpy(jobAction, name, sizeof(jobAction));
    strlcpy(jobLink, needsLink ? currentLink : "", sizeof(jobLink));
    jobPending = {};
    return startWorker(JobKind::Strava);
}

static bool startHistory(bool manual, int number, uint32_t started, uint32_t drawnGeneration) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None || (manual && gen != drawnGeneration)) {
        xSemaphoreGive(mtx);
        return false;
    }
    const char* error = nullptr;
    if (!savedToken[0] || !savedEmail[0]) error = i18n::pick("Sign in under Settings -> ACCOUNT first", "Log eerst in onder Instellingen -> ACCOUNT");
    else if (strncmp(savedUrl, "https://", 8)) error = i18n::pick("Strava requires an HTTPS server", "Strava vereist een HTTPS-server");
    else if (!deviceId[0]) error = i18n::pick("Could not save device ID", "Apparaat-ID opslaan mislukt");
    else if (metrics::view().state == metrics::State::Running || logger::sessionOpen() || logger::closing())
        error = i18n::pick("Stop recording before using Strava", "Stop de opname om Strava te gebruiken");
    auto* selected = manual && history ? history->find(number, started) : nullptr;
    if (!error && manual && (!selected || !currentLink[0] || !strava.athlete[0]))
        error = i18n::pick("Check the linked athlete first", "Controleer eerst de gekoppelde sporter");
    if (!error && (!manual || selected->id[0])) {
        void* memory = heap_caps_malloc(sizeof(History), MALLOC_CAP_SPIRAM);
        if (memory) jobHistory = new (memory) History;
        else error = i18n::pick("Not enough memory to check Strava", "Te weinig geheugen om Strava te controleren");
    }
    bool allowed = !manual;
    if (!error) {
        recordings::Info info;
        for (int i = 0; recordings::get(i, info); ++i) {
            if (info.ambiguous) continue;
            if (jobHistory) jobHistory->rows[jobHistory->count++] = {info.number, info.startUtc};
            if (manual && number == info.number && started == info.startUtc)
                allowed = selected->canSend(info.uploadable());
        }
        if (!allowed) error = i18n::pick("Check the recording and Strava status again", "Controleer de opname en de Strava-status opnieuw");
    }
    if (error) {
        free(jobHistory);
        jobHistory = nullptr;
        statusLocked(error, true);
        xSemaphoreGive(mtx);
        return false;
    }
    stravaCancelled = false;
    if (manual) {
        jobSession = *selected;
        strlcpy(jobLink, currentLink, sizeof(jobLink));
        jobPending = {};
        if (!selected->id[0]) {
            jobPending.number = number;
            randomId(jobPending.recording);
        }
    }
    return startWorker(manual ? JobKind::Manual : JobKind::History);
}

bool refreshStravaHistory() { return startHistory(false, 0, 0, 0); }

bool sendToStrava(int number, uint32_t started, uint32_t drawnGeneration) {
    return startHistory(true, number, started, drawnGeneration);
}

bool stravaHistoryPending() {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool pending = historyChanged;
    if (history) for (int i = 0; i < history->count && !pending; ++i)
        pending = session_sync::inProgress(history->rows[i].state);
    xSemaphoreGive(mtx);
    return pending;
}

StravaState stravaSession(int number, uint32_t started, char* message, size_t len, bool* stored) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    auto* row = history ? history->find(number, started) : nullptr;
    StravaState state = row ? row->state : StravaState::Unknown;
    if (stored) *stored = row && row->id[0] && state != StravaState::Conflict;
    if (message && len) strlcpy(message, row ? row->message : "", len);
    xSemaphoreGive(mtx);
    return state;
}

session_sync::Intent recordingStarted() {
    stravaCancelled = true;
    session_sync::Intent intent{};
#if !SIM_MODE
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (savedToken[0] && queue.enabled && queue.validFor(savedEmail, savedUrl)) {
        intent.generation = consentGeneration;
        randomId(intent.recording);
    }
    xSemaphoreGive(mtx);
#endif
    return intent;
}

void recordingClosed(int number, const session_sync::Intent& intent, bool complete) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (intent.generation == consentGeneration && queue.enabled) {
        if (!complete) statusLocked(i18n::pick("Strava needs an SD recording with raw IMU logging", "Strava vereist een SD-opname met ruwe IMU-gegevens"), true);
        else if (!queue.append(number, intent, consentGeneration))
            statusLocked(i18n::pick("Could not queue Strava recording. Check pending sessions.", "Toevoegen mislukt. Controleer de Strava-wachtrij."), true);
        else if (saveQueue()) {
            strlcpy(strava.message, i18n::pick("Waiting for Wi-Fi", "Wachten op Wi-Fi"), sizeof(strava.message));
            nextAttempt = millis() + 5000;
            backoff = 0;
            statusLocked("");
        }
    }
    xSemaphoreGive(mtx);
}

void pollStrava(bool idle) {
    static uint32_t lastPoll = 0;
    uint32_t now = millis();
    if (now - lastPoll < 1000) return;
    lastPoll = now;
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (strava.url[0] && now - qrStarted >= 600000) {
        strava.url[0] = '\0';
        strlcpy(strava.message, i18n::pick("QR expired. Connect again.", "QR-code verlopen. Maak opnieuw verbinding."), sizeof(strava.message));
        bump();
    }
    int pending = queue.nextReady(nextItem);
    if (!idle || interruptedCheck || job != JobKind::None || (pending < 0 && !processing) ||
        !savedToken[0] || !deviceId[0] || strncmp(savedUrl, "https://", 8) || (int32_t)(now - nextAttempt) < 0 ||
        net::state() == net::State::Connecting || (!net::connected() && !net::hasStoredNetwork()) ||
        net::scanning()) {
        xSemaphoreGive(mtx);
        return;
    }
    stravaCancelled = false;
    strcpy(jobAction, "status");
    jobLink[0] = '\0';
    jobPending = {};
    if (pending >= 0) {
        // Advance on every attempt so a missing card/file or a conflict
        // cannot starve later recordings. Only confirmed jobs are removed.
        nextItem = pending + 1;
        jobPending = queue.items[pending];
        strlcpy(jobLink, queue.link, sizeof(jobLink));
    }
    nextAttempt = now + 30000;
    startWorker(JobKind::Auto);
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
    if (strcmp(savedUrl, url && url[0] ? url : DEFAULT_URL)) {
        clearUploads();
        // Never forward an existing bearer token to another server.
        savedToken[0] = savedOwner[0] = '\0';
    }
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

int pendingList(int* out, int cap) {
    int count = 0;
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job == JobKind::None && verified && out && cap > 0) {
        for (int i = 0; i < checkCount && count < cap; ++i)
            if (checks[i].number >= 0 && checks[i].match == session_sync::Match::Missing) out[count++] = checks[i].number;
    }
    xSemaphoreGive(mtx);
    return count;
}

bool startBatch(const int* numbers, int count) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job != JobKind::None || !verified || logger::sessionOpen()) {
        xSemaphoreGive(mtx);
        return false;
    }
    batchPickN = 0;
    if (numbers && count > 0) {
        if (count > MAX_UPLOADED) count = MAX_UPLOADED;
        for (int i = 0; i < count; ++i) batchPick[batchPickN++] = (int16_t)numbers[i];
    }
    stopping = false;
    return startWorker(JobKind::Batch);
}

bool uploadPending() { return startBatch(nullptr, 0); }

bool uploadSelected(const int* numbers, int count) {
    if (!numbers || count <= 0) return false;
    return startBatch(numbers, count);
}

void stopAfterCurrent() { stopping = true; }

void forgetSession(int number) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (job == JobKind::None) {
        if (history) for (int i = 0; i < history->count; ++i) {
            if (history->rows[i].number == number) history->rows[i] = history->rows[--history->count];
        }
        unsigned before = queue.count;
        for (int i = queue.count - 1; i >= 0; --i)
            if (queue.items[i].number == number) queue.remove(i);
        if (queue.count != before) {
            saveQueue();
            bump();
        }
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

const TeamPicker* teamPicker(const UploadMeta& meta) {
    // Full rosters are ~3 KB each. Keep them off the drawing stack, which
    // also needs a full-width antialiasing buffer for startup labels.
    xSemaphoreTake(mtx, portMAX_DELAY);
    TeamPicker* picker = nullptr;
    if (cachedTeamCount > 0) {
        picker = &teamCache->picker;
        picker->count = cachedTeamCount;
        picker->hasSelection = false;
        for (int i = 0; i < cachedTeamCount; ++i) {
            const TeamContext& t = teamCache->teams[i];
            picker->options[i] = t;
            if (meta.teamId == t.id && meta.clubId == t.clubId) {
                picker->selected = t;
                picker->hasSelection = true;
            }
        }
    }
    xSemaphoreGive(mtx);
    return picker;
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
