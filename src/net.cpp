#include "net.h"
#include "i18n.h"

#include <DNSServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_hosted_os_abstraction.h>
#include <mbedtls/platform.h>

#include <atomic>
#include <cstring>

#include "hr.h"
#include "nvs_backup.h"

namespace net {
namespace {

constexpr uint32_t CONNECT_TIMEOUT_MS = 20000;
constexpr uint32_t SCAN_INTERVAL_MS = 15000;
constexpr int MAX_SAVED = 8;

struct SavedNet {
    char ssid[33];
    char pass[65];
};

std::atomic<State> st{State::Off};
SemaphoreHandle_t radio = nullptr;
std::atomic<bool> active{false}, joinRequested{false}, leaveRequested{false};
bool disconnectPending = false;
SavedNet savedNets[MAX_SAVED];
int savedN = 0;

// Auto-join state when multiple networks are saved: scan first, then try each matching
// saved network in order of signal strength.
bool autoJoining = false;
bool autoJoinScanning = false;
int autoQueue[MAX_SAVED];
int autoQueueN = 0;
int autoQueuePos = 0;
uint32_t lastScanCompleteMs = 0;

// The bundled P4 libraries force TLS into internal memory. After using the
// map picker, even 100 KiB free may not fit both 16 KiB TLS record buffers.
// Internal DMA RAM is the scarce pool: Wi-Fi can empty it, and hardware AES
// then cannot allocate its descriptors. Keep TLS buffers in PSRAM.
constexpr size_t TLS_ALIGN = 64;

void* tlsCalloc(size_t n, size_t size) {
    if (!n || !size || size > (SIZE_MAX - (TLS_ALIGN - 1)) / n) return nullptr;
    const size_t bytes = n * size;
    const size_t padded = (bytes + (TLS_ALIGN - 1)) & ~(TLS_ALIGN - 1);
    void* p = heap_caps_aligned_alloc(TLS_ALIGN, padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_aligned_alloc(TLS_ALIGN, padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // Limit internal RAM fallback to small allocations to preserve DMA headroom.
    if (!p && bytes < 256) p = heap_caps_aligned_alloc(TLS_ALIGN, padded, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) memset(p, 0, padded);
    return p;
}

// ESP-Hosted 2.13.1 asserts in sdio_read_task if a growing streaming RX
// buffer doesn't fit alongside the old one (esp-hosted-mcu#243). Packet
// buffers fit in DMA-capable PSRAM. Prefer that for every size so Wi-Fi
// does not empty the internal DMA heap used by hardware AES.
decltype(g_hosted_osi_funcs._h_malloc_align) hostedAlloc;
std::atomic<unsigned> hostedPsramAllocs{0};
void* hostedDmaAlloc(size_t size, size_t align) {
    if (!size || !align || size > SIZE_MAX - (align - 1)) return nullptr;
    const size_t padded = ((size + align - 1) / align) * align;
    void* p = heap_caps_aligned_alloc(align, padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (p) {
        ++hostedPsramAllocs;
        return p;
    }
    return hostedAlloc(size, align);
}

// The UI may never wait behind a network request. Only the main loop
// changes the station configuration, including retries requested by workers.
struct Control {
    bool locked = radio && xSemaphoreTake(radio, 0) == pdTRUE;
    ~Control() { if (locked) xSemaphoreGive(radio); }
};

uint32_t connectStartMs = 0;
String pendingSsid, pendingPass, currentSsid;

WebServer* server = nullptr;
DNSServer* dns = nullptr;
constexpr char apName[] = "OpenRowCoach";
uint32_t lastScanMs = 0;
uint32_t connectedInSetupMs = 0;
bool connectFromPage = false;  // only a network chosen on the setup page closes the setup network

constexpr int MAX_APS = 20;
Ap aps[MAX_APS];
int apN = 0;
std::atomic<bool> scanWanted{false};
bool scanWatch = false;
uint32_t scanGen = 0;
uint32_t lastAutoScan = 0;

void collectScan(int n) {
    Ap tmp[32];
    int tn = 0;
    for (int i = 0; i < n; i++) {
        String s = WiFi.SSID(i);
        if (!s.length() || s.length() > 32) continue;
        int rssi = WiFi.RSSI(i);
        bool open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
        int found = -1;
        for (int j = 0; j < tn; j++)
            if (strcmp(tmp[j].ssid, s.c_str()) == 0) found = j;
        if (found >= 0) {
            if (rssi > tmp[found].rssi) {
                tmp[found].rssi = (int8_t)rssi;
                tmp[found].open = open;
            }
            continue;
        }
        if (tn >= (int)(sizeof(tmp) / sizeof(tmp[0]))) continue;
        strlcpy(tmp[tn].ssid, s.c_str(), sizeof(tmp[tn].ssid));
        tmp[tn].rssi = (int8_t)rssi;
        tmp[tn].open = open;
        tn++;
    }
    for (int i = 1; i < tn; i++) {
        Ap key = tmp[i];
        int j = i;
        while (j > 0 && tmp[j - 1].rssi < key.rssi) {
            tmp[j] = tmp[j - 1];
            j--;
        }
        tmp[j] = key;
    }
    apN = tn < MAX_APS ? tn : MAX_APS;
    for (int i = 0; i < apN; i++) aps[i] = tmp[i];
    lastScanCompleteMs = millis();
    scanGen++;
}

String htmlEscape(const String& s) {
    String o;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '&') o += "&amp;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

const char* PAGE_HEAD =
    "<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>OpenRowCoach Wi-Fi</title><style>body{font-family:sans-serif;margin:24px;max-width:420px}"
    "input,button{font-size:18px;width:100%;padding:10px;margin:6px 0 14px;box-sizing:border-box}"
    "button{background:#1565c0;color:#fff;border:0;border-radius:6px}</style></head><body>";

void handleRoot() {
    String page = PAGE_HEAD;
    page += "<h2>OpenRowCoach</h2><p>";
    page += i18n::pick("Choose the Wi-Fi network OpenRowCoach should use to download maps (2.4 GHz only).",
                       "Kies het Wi-Fi-netwerk waarmee OpenRowCoach kaarten downloadt (alleen 2,4 GHz).");
    page += "</p><form method=post action=/save><label>";
    page += i18n::pick("Network", "Netwerk");
    page += "</label><input name=s list=nets autocomplete=off required><datalist id=nets>";
    int n = WiFi.scanComplete();
    for (int i = 0; i < n; i++) {
        String s = WiFi.SSID(i);
        if (s.length()) page += "<option value=\"" + htmlEscape(s) + "\">";
    }
    page += "</datalist><label>";
    page += i18n::pick("Password", "Wachtwoord");
    page += "</label><input name=p type=password autocomplete=off><button>";
    page += i18n::pick("Connect", "Verbinden");
    page += "</button></form>";
    if (n > 0) {
        page += i18n::pick("<p>Networks in range:<br>", "<p>Netwerken binnen bereik:<br>");
        for (int i = 0; i < n && i < 15; i++) page += htmlEscape(WiFi.SSID(i)) + " (" + WiFi.RSSI(i) + " dBm)<br>";
        page += "</p>";
    }
    page += "</body></html>";
    server->send(200, "text/html", page);
}

void handleSave() {
    String s = server->arg("s"), p = server->arg("p");
    s.trim();
    if (s.isEmpty()) {
        server->sendHeader("Location", "/");
        server->send(302);
        return;
    }
    String page = PAGE_HEAD;
    page += i18n::pick("<h2>Connecting...</h2><p>OpenRowCoach is joining <b>",
                       "<h2>Verbinden...</h2><p>OpenRowCoach maakt verbinding met <b>");
    page += htmlEscape(s);
    page += i18n::pick("</b>. Watch its screen: the top bar shows WIFI when it worked. This setup network then "
                       "closes; if the password was wrong, it stays open so you can try again.",
                       "</b>. Zodra WIFI boven in beeld staat, sluit dit instelnetwerk. "
                       "Bij een onjuist wachtwoord blijft het open en kun je het opnieuw proberen.");
    page += "</p></body></html>";
    server->send(200, "text/html", page);
    connect(s.c_str(), p.c_str(), Serial);
    connectFromPage = true;
}

// Phones probe a fixed URL to detect a captive portal; send everything to the form.
void handleOther() {
    server->sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/");
    server->send(302);
}

int findSaved(const char* ssid) {
    if (!ssid || !ssid[0]) return -1;
    for (int i = 0; i < savedN; i++)
        if (strcmp(savedNets[i].ssid, ssid) == 0) return i;
    return -1;
}

void loadSaved() {
    savedN = 0;
    Preferences prefs;
    if (!prefs.begin("net", true)) return;
    int n = prefs.getUChar("n", 0);
    if (n > MAX_SAVED) n = MAX_SAVED;
    for (int i = 0; i < n; i++) {
        char sk[8], pk[8];
        snprintf(sk, sizeof(sk), "s%d", i);
        snprintf(pk, sizeof(pk), "p%d", i);
        String s = prefs.getString(sk, "");
        if (s.isEmpty() || s.length() > 32) continue;
        String p = prefs.getString(pk, "");
        strlcpy(savedNets[savedN].ssid, s.c_str(), sizeof(savedNets[savedN].ssid));
        strlcpy(savedNets[savedN].pass, p.c_str(), sizeof(savedNets[savedN].pass));
        savedN++;
    }
    if (savedN == 0) {
        // Migrate legacy single-network storage.
        String s = prefs.getString("ssid", "");
        if (!s.isEmpty() && s.length() <= 32) {
            String p = prefs.getString("pass", "");
            strlcpy(savedNets[0].ssid, s.c_str(), sizeof(savedNets[0].ssid));
            strlcpy(savedNets[0].pass, p.c_str(), sizeof(savedNets[0].pass));
            savedN = 1;
        }
    }
    prefs.end();
}

void persistSaved() {
    Preferences prefs;
    if (!prefs.begin("net", false)) return;
    prefs.putUChar("n", (uint8_t)savedN);
    for (int i = 0; i < MAX_SAVED; i++) {
        char sk[8], pk[8];
        snprintf(sk, sizeof(sk), "s%d", i);
        snprintf(pk, sizeof(pk), "p%d", i);
        if (i < savedN) {
            prefs.putString(sk, savedNets[i].ssid);
            prefs.putString(pk, savedNets[i].pass);
        } else {
            prefs.remove(sk);
            prefs.remove(pk);
        }
    }
    if (savedN > 0) {
        prefs.putString("ssid", savedNets[0].ssid);
        prefs.putString("pass", savedNets[0].pass);
    } else {
        prefs.remove("ssid");
        prefs.remove("pass");
    }
    prefs.end();
    nvs_backup::markDirty();
}

void rememberNetwork(const String& s, const String& p) {
    if (s.isEmpty() || s.length() > 32) return;
    int idx = findSaved(s.c_str());
    if (idx == 0 && strcmp(savedNets[0].pass, p.c_str()) == 0) return;  // already first with same password
    SavedNet entry = {};
    strlcpy(entry.ssid, s.c_str(), sizeof(entry.ssid));
    strlcpy(entry.pass, p.c_str(), sizeof(entry.pass));
    if (idx > 0) {
        for (int i = idx; i > 0; i--) savedNets[i] = savedNets[i - 1];
        savedNets[0] = entry;
    } else if (idx < 0) {
        int move = savedN < MAX_SAVED ? savedN : MAX_SAVED - 1;
        for (int i = move; i > 0; i--) savedNets[i] = savedNets[i - 1];
        savedNets[0] = entry;
        if (savedN < MAX_SAVED) savedN++;
    } else {
        savedNets[0] = entry;
    }
    persistSaved();
}

bool beginJoin(const char* ssid, const char* pass, Print& out) {
    String s = ssid ? ssid : "", p = pass ? pass : "";
    out.printf("[wifi] connecting to '%s' (password %u chars)...\n", s.c_str(), (unsigned)p.length());
    connectFromPage = false;
    pendingSsid = s;
    pendingPass = p;
    currentSsid = s;
    WiFi.mode(server ? WIFI_AP_STA : WIFI_STA);
    WiFi.begin(s.c_str(), p.c_str());
    connectStartMs = millis();
    st = State::Connecting;
    return true;
}

void buildAutoQueue() {
    autoQueueN = 0;
    autoQueuePos = 0;
    // aps[] is sorted strongest-first; add any saved network seen in the scan in that order.
    for (int i = 0; i < apN; i++) {
        int idx = findSaved(aps[i].ssid);
        if (idx >= 0 && autoQueueN < MAX_SAVED) autoQueue[autoQueueN++] = idx;
    }
    // If nothing matched (e.g. hidden SSID or empty scan), fall back to most-recently-used order.
    if (autoQueueN == 0) {
        for (int i = 0; i < savedN && autoQueueN < MAX_SAVED; i++) autoQueue[autoQueueN++] = i;
    }
}

bool startNextAutoJoin(Print& out) {
    if (autoQueuePos >= autoQueueN) {
        autoJoining = false;
        return false;
    }
    int idx = autoQueue[autoQueuePos++];
    return beginJoin(savedNets[idx].ssid, savedNets[idx].pass, out);
}

// Main loop only, either under Control or on behalf of the transfer owner.
void stopStation() {
    disconnectPending = false;
    autoJoining = false;
    autoJoinScanning = false;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    st = State::Off;
}

bool startConnection(const char* ssid, const char* pass, Print& out) {
    autoJoining = false;
    autoJoinScanning = false;
    if (ssid && ssid[0]) {
        if (!pass) {
            int idx = findSaved(ssid);
            if (idx >= 0) return beginJoin(savedNets[idx].ssid, savedNets[idx].pass, out);
            pass = "";
        }
        return beginJoin(ssid, pass, out);
    }
    if (savedN == 0) {
        out.println("[wifi] ERR no stored network; send W <ssid> <password>");
        st = State::Failed;
        return false;
    }
    if (savedN == 1) {
        return beginJoin(savedNets[0].ssid, savedNets[0].pass, out);
    }
    // Multiple saved networks: pick the strongest one in range.
    autoJoining = true;
    if (apN > 0 && lastScanCompleteMs && millis() - lastScanCompleteMs < 30000) {
        buildAutoQueue();
        return startNextAutoJoin(out);
    }
    out.printf("[wifi] scanning for %d saved networks...\n", savedN);
    WiFi.mode(server ? WIFI_AP_STA : WIFI_STA);
    WiFi.scanNetworks(true);
    autoJoinScanning = true;
    connectStartMs = millis();
    st = State::Connecting;
    return true;
}

}  // namespace

void begin() {
    // Install before either BLE or Wi-Fi starts the shared transport.
    if (ESP.getPsramSize()) {
        mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free);
        if (!hostedAlloc) {
            hostedAlloc = g_hosted_osi_funcs._h_malloc_align;
            g_hosted_osi_funcs._h_malloc_align = hostedDmaAlloc;
        }
    }
    WiFi.setHostname(apName);
    radio = xSemaphoreCreateMutex();
    loadSaved();
}

void logMemory(const char* stage) {
    constexpr uint32_t dmaInternal = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    Serial.printf("[radio] %s heap=%u largest=%u dma=%u dmaLargest=%u stackMin=%u sdioPsram=%u\n", stage,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(dmaInternal),
                  (unsigned)heap_caps_get_largest_free_block(dmaInternal),
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr), hostedPsramAllocs.load());
}

Transfer::Transfer(const char* label, Mode policy) : name(label), mode(policy) {
    if (!radio || xSemaphoreTake(radio, pdMS_TO_TICKS(15000)) != pdTRUE) {
        Serial.printf("[radio] %s: busy\n", name);
        return;
    }
    // Setup owns its own scans. Let an existing settings scan finish first.
    active = true;
    uint32_t start = millis();
    while (scanWanted && millis() - start < 8000) vTaskDelay(pdMS_TO_TICKS(50));
    if (server || scanWanted || !hr::pauseForWifi(mode == Mode::Exclusive)) {
        Serial.printf("[radio] %s: radio unavailable\n", name);
        active = false;
        xSemaphoreGive(radio);
        return;
    }
    acquired = true;
    Serial.printf("[radio] %s: %s paused after %lu ms\n", name,
                  mode == Mode::Exclusive ? "BLE scan and links" : "BLE scan", (unsigned long)(millis() - start));
    logMemory(name);
}

Transfer::~Transfer() {
    if (!acquired) return;
    if (mode == Mode::Exclusive && joinedHere) {
        // Keep the radio and BLE pause until the main loop has shut the
        // temporary station down, including after a failed or timed-out join.
        leaveRequested = true;
        while (leaveRequested) vTaskDelay(pdMS_TO_TICKS(10));
    }
    logMemory(name);
    hr::resumeAfterWifi();
    Serial.printf("[radio] %s: BLE resume requested\n", name);
    active = false;
    xSemaphoreGive(radio);
}

bool Transfer::ensureConnected(const std::atomic<bool>* cancelled) {
    if (!acquired || (cancelled && *cancelled)) return false;
    if (connected()) return true;
    if (state() != State::Connecting) joinedHere = true;
    joinRequested = true;
    uint32_t start = millis();
    uint32_t limit = savedN > 1 ? CONNECT_TIMEOUT_MS + 10000 : CONNECT_TIMEOUT_MS + 3000;
    while (millis() - start < limit) {
        if (cancelled && *cancelled) break;
        if (!joinRequested && state() != State::Connecting) return connected();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    joinRequested = false;
    return false;
}

bool transferring() { return active; }

bool connect(const char* ssid, const char* pass, Print& out) {
    Control control;
    if (!control.locked) return false;
    disconnectPending = false;
    return startConnection(ssid, pass, out);
}

void loop(Print& out) {
    if (leaveRequested) {
        stopStation();
        leaveRequested = false;
        return;
    }
    if (disconnectPending) disconnect();
    if (joinRequested) {
        if (st != State::Connecting && !connected()) startConnection(nullptr, nullptr, out);
        joinRequested = false;
    }
    if (st == State::Connecting) {
        if (autoJoinScanning) {
            int n = WiFi.scanComplete();
            if (n >= 0) {
                collectScan(n);
                WiFi.scanDelete();
                autoJoinScanning = false;
                buildAutoQueue();
                if (!startNextAutoJoin(out)) {
                    if (!server) WiFi.mode(WIFI_OFF);
                    st = State::Failed;
                }
            } else if (n == WIFI_SCAN_FAILED || millis() - connectStartMs > 10000) {
                autoJoinScanning = false;
                buildAutoQueue();
                if (!startNextAutoJoin(out)) {
                    if (!server) WiFi.mode(WIFI_OFF);
                    st = State::Failed;
                }
            }
        } else if (WiFi.status() == WL_CONNECTED) {
            out.printf("[wifi] OK %s rssi %d dBm in %lu ms\n", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                       (unsigned long)(millis() - connectStartMs));
            autoJoining = false;
            rememberNetwork(pendingSsid, pendingPass);
            st = State::Connected;
            if (server && connectFromPage) connectedInSetupMs = millis();
            connectFromPage = false;
        } else if (millis() - connectStartMs > CONNECT_TIMEOUT_MS ||
                   (autoJoining && WiFi.status() == WL_NO_SSID_AVAIL && millis() - connectStartMs > 3000)) {
            // 1 = network not found (or 5 GHz only), 4 = connect failed (usually wrong password).
            out.printf("[wifi] ERR not connected to '%s' after %lu ms (status %d)\n", pendingSsid.c_str(),
                       (unsigned long)(millis() - connectStartMs), (int)WiFi.status());
            WiFi.disconnect(false);
            if (autoJoining && startNextAutoJoin(out)) {
                // Trying the next saved network in range.
            } else {
                autoJoining = false;
                if (!server) WiFi.mode(WIFI_OFF);
                st = State::Failed;
            }
        }
    } else if (st == State::Connected && WiFi.status() != WL_CONNECTED) {
        out.println("[wifi] connection lost");
        st = State::Failed;
    }

    if (server) {
        dns->processNextRequest();
        server->handleClient();
        if (WiFi.scanComplete() != WIFI_SCAN_RUNNING && millis() - lastScanMs > SCAN_INTERVAL_MS &&
            st != State::Connecting) {
            lastScanMs = millis();
            WiFi.scanNetworks(true);
        }
        // Give the phone a moment to load the reply before the setup network closes.
        if (connectedInSetupMs && millis() - connectedInSetupMs > 5000) stopSetup();
    }

    if (scanWanted) {
        int n = WiFi.scanComplete();
        if (n >= 0) {
            collectScan(n);
            WiFi.scanDelete();
            scanWanted = false;
        } else if (n == WIFI_SCAN_FAILED) {
            scanWanted = false;
            scanGen++;
        }
    } else if (scanWatch && !server && st != State::Connecting &&
               WiFi.scanComplete() != WIFI_SCAN_RUNNING && millis() - lastAutoScan > SCAN_INTERVAL_MS) {
        beginScan();
    }
}

void disconnect() {
    if (server) stopSetup();
    Control control;
    disconnectPending = !control.locked;
    if (disconnectPending) return;
    stopStation();
}

void cancelDisconnect() { disconnectPending = false; }

void forget() {
    if (transferring()) return;
    disconnect();
    if (disconnectPending) return;
    savedN = 0;
    persistSaved();
    currentSsid = "";
    pendingSsid = "";
    pendingPass = "";
}

void beginScan() {
    Control control;
    if (!control.locked || st == State::Connecting) return;
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
    if (!server && WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
    lastAutoScan = millis();
    scanWanted = true;
    WiFi.scanNetworks(true);
}

void watchScan(bool on) {
    scanWatch = on;
    if (on) beginScan();
}

bool scanning() { return scanWanted || WiFi.scanComplete() == WIFI_SCAN_RUNNING; }

uint32_t scanGeneration() { return scanGen; }

int apCount() { return apN; }

const Ap* ap(int index) {
    if (index < 0 || index >= apN) return nullptr;
    return &aps[index];
}

bool hasStoredNetwork() { return savedN > 0; }

int storedCount() { return savedN; }

bool isStored(const char* ssid) { return findSaved(ssid) >= 0; }

const char* storedSsid() { return savedN > 0 ? savedNets[0].ssid : ""; }

State state() { return st; }

bool connected() { return st == State::Connected && WiFi.status() == WL_CONNECTED; }

const char* ssid() {
    return currentSsid.isEmpty() ? storedSsid() : currentSsid.c_str();
}

void startSetup(Print& out) {
    Control control;
    if (!control.locked || server) return;
    disconnectPending = false;
    WiFi.mode(WIFI_AP_STA);
    if (!WiFi.softAP(apName)) {
        out.println("[wifi] ERR could not start the setup network");
        WiFi.mode(st == State::Off || st == State::Failed ? WIFI_OFF : WIFI_STA);
        return;
    }
    dns = new DNSServer();
    dns->start(53, "*", WiFi.softAPIP());
    server = new WebServer(80);
    server->on("/", HTTP_GET, handleRoot);
    server->on("/save", HTTP_POST, handleSave);
    server->onNotFound(handleOther);
    server->begin();
    connectedInSetupMs = 0;
    lastScanMs = millis();
    WiFi.scanNetworks(true);
    out.printf("[wifi] setup network '%s' open, page at http://%s/\n", apName,
               WiFi.softAPIP().toString().c_str());
}

void stopSetup() {
    Control control;
    if (!control.locked || !server) return;
    server->stop();
    delete server;
    server = nullptr;
    dns->stop();
    delete dns;
    dns = nullptr;
    WiFi.scanDelete();
    WiFi.softAPdisconnect(true);
    WiFi.mode(st == State::Connected || st == State::Connecting ? WIFI_STA : WIFI_OFF);
    connectedInSetupMs = 0;
    Serial.println("[wifi] setup network closed");
}

bool setupActive() { return server != nullptr; }

bool setupClosing() { return server && connectedInSetupMs; }

const char* setupName() { return apName; }

}  // namespace net
