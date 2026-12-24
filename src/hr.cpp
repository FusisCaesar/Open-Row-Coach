#include "hr.h"

#include <Arduino.h>
#include <Preferences.h>
#include "nvs_backup.h"

#include <atomic>

#include "ble_receiver.h"
#include "oar_control.h"
#include "oars.h"
#include "remote.h"

#if SIM_MODE
#include "board.h"
#include "sim.h"
#else
#include <BLEDevice.h>
#include <esp_heap_caps.h>
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#endif

namespace hr {
namespace {

constexpr uint32_t STALE_MS = 5000;

std::atomic<State> st{State::Off};
std::atomic<int> bpm{0};
std::atomic<int> rrMs{0};
std::atomic<uint32_t> lastMs{0};
std::atomic<bool> saved{false};
std::atomic<bool> pairingNow{false};
std::atomic<bool> found{false};
enum class Pause { Running, ScanRequested, ExclusiveRequested, Stopped, Failed };
std::atomic<Pause> pauseState{Pause::Running};
bool blePaused() { return pauseState != Pause::Running; }
std::atomic<bool> scanning{false};
std::atomic<uint32_t> adverts{0}, retained{0}, errors{0}, refreshes{0}, resets{0}, cancelled{0};
std::atomic<int> lastError{0};

portMUX_TYPE nameMux = portMUX_INITIALIZER_UNLOCKED;
char savedName[24] = "";

void setName(const char* n) {
    portENTER_CRITICAL(&nameMux);
    strlcpy(savedName, n, sizeof(savedName));
    portEXIT_CRITICAL(&nameMux);
}

#if !SIM_MODE

constexpr uint32_t CONNECT_TIMEOUT_MS = 6000;
constexpr uint32_t PAIR_SCAN_S = 6;
constexpr uint32_t RESCAN_S = 4;
constexpr int FAILS_BEFORE_RESCAN = 3;
constexpr uint32_t RETRY_MIN_MS = 2000, RETRY_MAX_MS = 30000;

enum class Cmd : uint8_t { None, Pair, Forget };
std::atomic<Cmd> cmd{Cmd::None};

// Only the HR task and its single link worker use the client and saved address.
String savedAddr;
uint8_t savedType = 0;
BLEClient* client = nullptr;
std::atomic<bool> linkUp{false};

BLEUUID hrsUuid() { return BLEUUID((uint16_t)0x180D); }
BLEUUID measurementUuid() { return BLEUUID((uint16_t)0x2A37); }

class ClientCallbacks : public BLEClientCallbacks {
    void onConnect(BLEClient*) override {}
    void onDisconnect(BLEClient*) override { linkUp = false; }
};
ClientCallbacks clientCallbacks;

// The Shelly BLU button is only listened to: every advertisement goes to the remote module.
constexpr uint32_t REMOTE_PAIR_MS = 15000;

std::atomic<uint32_t> lastAdvertMs{0};

// When the saved heart rate sensor was last heard advertising (needs the scan to be running).
constexpr uint32_t HR_HEARD_MS = 1000;
constexpr int SILENT_CHECKS_BEFORE_RESCAN = 30;  // one per second
std::atomic<uint32_t> hrHeardMs{0};
portMUX_TYPE hrAddrMux = portMUX_INITIALIZER_UNLOCKED;
uint8_t hrAddr[6] = {0};
bool hrAddrValid = false;

receiver::Watchdog watchdog;
receiver::Search search;
bool searching = false;  // protected by hrAddrMux
std::atomic<uint32_t> lastReadingMs{0};  // only real notifications, never a new connection

void noteError(int rc) {
    lastError = rc;
    ++errors;
}

// Arduino BLEScan keeps a heap entry per address even in duplicate-callback
// mode. Consume NimBLE reports directly; the payload lives only for this call.
int onGap(ble_gap_event* event, void*) {
    if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        scanning = false;
        if (event->disc_complete.reason) noteError(event->disc_complete.reason);
        return 0;
    }
    if (event->type != BLE_GAP_EVENT_DISC) return 0;
    const auto& d = event->disc;
    uint32_t now = millis();
    lastAdvertMs = now;
    ++adverts;
    portENTER_CRITICAL(&hrAddrMux);
    if (hrAddrValid && memcmp(hrAddr, d.addr.val, 6) == 0) hrHeardMs = now;
    if (searching) {
        search.observe(d.addr.val, d.addr.type, d.rssi, d.data, d.length_data);
        retained = search.count;
    }
    portEXIT_CRITICAL(&hrAddrMux);
    // The native address bytes match BLEAddress(ble_addr_t).getNative().
    remote::onAdvert(d.addr.val, d.addr.type, d.rssi, d.data, d.length_data);
    oars::onAdvert(d.addr.val, d.addr.type, d.rssi, d.data, d.length_data);
    return 0;
}

// The background scan has two listeners: the Shelly button and the oar sensors (oars.cpp). It runs while
// either is wanted.
bool wantBackgroundScan() { return remote::hasSaved() || oars::wantsScan(); }

bool remoteScanStart(bool active = false) {
    if (blePaused()) return false;
    if (!ble_hs_synced()) {
        scanning = false;
        return false;
    }
    if (scanning && ble_gap_disc_active()) return true;
    ble_gap_disc_params params{};
    params.passive = !active;
    params.itvl = params.window = 160;  // 100 ms, no blind interval
    params.filter_duplicates = 0;       // every new angle matters
    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &params, onGap, nullptr);
    scanning = rc == 0;
    if (rc) noteError(rc);
    return !rc;
}

bool remoteScanStop() {
    if (!scanning && !ble_gap_disc_active()) return true;
    int rc = ble_gap_disc_cancel();
    if (rc && rc != BLE_HS_EALREADY) {
        noteError(rc);
        return false;
    }
    scanning = false;
    return !ble_gap_disc_active();
}

using receiver::age;

void remoteScanWatchdog() {
    uint32_t now = millis();
    if (blePaused()) {
        watchdog.suspend(now);
        return;
    }
    if (!oars::hasSaved() || !saved) watchdog.armed = false;
    uint32_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    auto action = watchdog.check(now, heap, age(now, lastAdvertMs),
                                 oars::hasSaved() ? age(now, oars::lastPacketMs()) : UINT32_MAX,
                                 saved ? age(now, lastReadingMs) : UINT32_MAX);
    if (action == receiver::Action::None) return;
    if (action == receiver::Action::ResetHost) {
        Serial.printf("[ble] crew and HR still silent, resetting Bluetooth only (heap %u)\n", (unsigned)heap);
        ++resets;
        scanning = false;
        linkUp = false;
        hrHeardMs = 0;
        if (saved) st = State::Lost;
        ble_hs_sched_reset(BLE_HS_ECONTROLLER);
        return;
    }
    ++refreshes;
    const char* reason = action == receiver::Action::LowHeap ? "low heap" :
                         action == receiver::Action::CrewLost ? "crew and HR silent" : "quiet scan";
    Serial.printf("[ble] refresh: %s (heap %u)\n", reason, (unsigned)heap);
    if (remoteScanStop()) remoteScanStart();
}

// Keeps the saved sensor's address as bytes for the advertisement callback.
void publishAddr(const String& addr) {
    portENTER_CRITICAL(&hrAddrMux);
    hrAddrValid = false;
    portEXIT_CRITICAL(&hrAddrMux);
    hrHeardMs = 0;
    if (addr.length() != 17) return;
    BLEAddress a(addr);
    portENTER_CRITICAL(&hrAddrMux);
    memcpy(hrAddr, a.getNative(), 6);
    hrAddrValid = true;
    portEXIT_CRITICAL(&hrAddrMux);
}

void loadSaved() {
    Preferences prefs;
    prefs.begin("hr", true);
    savedAddr = prefs.getString("addr", "");
    savedType = prefs.getUChar("type", 0);
    String name = prefs.getString("name", "");
    prefs.end();
    setName(name.c_str());
    saved = savedAddr.length() > 0;
    publishAddr(savedAddr);
}

void store(const String& addr, uint8_t type, const String& name) {
    Preferences prefs;
    prefs.begin("hr", false);
    prefs.putString("addr", addr);
    prefs.putUChar("type", type);
    prefs.putString("name", name);
    prefs.end();
    nvs_backup::markDirty();
    savedAddr = addr;
    savedType = type;
    setName(name.c_str());
    saved = addr.length() > 0;
    publishAddr(addr);
}

// Heart Rate Measurement (0x2A37): flags, 8- or 16-bit bpm, optional energy expended, then RR intervals in 1/1024 s.
void onMeasurement(BLERemoteCharacteristic*, uint8_t* d, size_t n, bool) {
    if (n < 2) return;
    uint8_t flags = d[0];
    size_t i;
    int v;
    if (flags & 0x01) {
        if (n < 3) return;
        v = d[1] | (d[2] << 8);
        i = 3;
    } else {
        v = d[1];
        i = 2;
    }
    if (flags & 0x08) i += 2;
    if (flags & 0x10) {
        for (; i + 1 < n; i += 2) rrMs = (int)(((d[i] | (d[i + 1] << 8)) * 1000 + 512) / 1024);
    }
    bpm = v;
    lastMs = millis();
    lastReadingMs = lastMs.load();
}

// Active scans receive names in scan responses, but still deliver the oars
// and button immediately. No wait for a blocking scan or unbounded results.
bool scanFor(uint32_t seconds, bool byName) {
    if (!remoteScanStop()) return false;
    receiver::Search fresh;
    portENTER_CRITICAL(&nameMux);
    if (byName) strlcpy(fresh.want, savedName, sizeof(fresh.want));
    portEXIT_CRITICAL(&nameMux);
    portENTER_CRITICAL(&hrAddrMux);
    search = fresh;
    searching = true;
    portEXIT_CRITICAL(&hrAddrMux);
    bool started = remoteScanStart(true);
    uint32_t start = millis();
    while (started && scanning && !blePaused() && millis() - start < seconds * 1000)
        vTaskDelay(pdMS_TO_TICKS(50));
    bool stopped = remoteScanStop();
    portENTER_CRITICAL(&hrAddrMux);
    searching = false;
    receiver::Candidate best = search.best;
    retained = 0;
    portEXIT_CRITICAL(&hrAddrMux);
    if (!stopped || !best.hr || blePaused()) return false;
    ble_addr_t native{};
    memcpy(native.val, best.addr, 6);
    native.type = best.type;
    String addr = BLEAddress(native).toString();
    if (byName && addr == savedAddr && best.type == savedType) return false;
    String name = best.name[0] ? String(best.name) : addr;
    store(addr, best.type, name);
    Serial.printf("[hr] %s %s '%s' rssi %d\n", byName ? "found again at" : "paired", addr.c_str(), name.c_str(),
                  best.rssi);
    return true;
}

// Many sensors (Garmin watches among them) advertise without a name; the Device Name
// characteristic (Generic Access 0x1800 / 0x2A00) still has it once connected.
void readDeviceName() {
    if (String(savedName) != savedAddr) return;
    String n = client->getValue(BLEUUID((uint16_t)0x1800), BLEUUID((uint16_t)0x2A00));
    n.trim();
    if (n.isEmpty()) return;
    store(savedAddr, savedType, n.substring(0, sizeof(savedName) - 1));
    Serial.printf("[hr] sensor name '%s'\n", n.c_str());
}

// Arduino 3.3.12's NimBLE client ignores the timeout argument and can
// wait 31 s. Let the radio owner cancel the GAP procedure and resume
// discovery even if the client is still waiting for MTU/service discovery.
enum class LinkAttempt { Connecting, Discovering, Failed, Ready };
std::atomic<LinkAttempt> attempt{LinkAttempt::Failed};

bool openLink() {
    if (!client->connect(BLEAddress(savedAddr, savedType), savedType, CONNECT_TIMEOUT_MS)) return false;
    attempt = LinkAttempt::Discovering;
    BLERemoteService* svc = client->getService(hrsUuid());
    BLERemoteCharacteristic* ch = svc ? svc->getCharacteristic(measurementUuid()) : nullptr;
    bpm = 0;
    rrMs = 0;
    lastMs = millis();
    if (!ch || !ch->canNotify() || !ch->subscribe(true, onMeasurement)) {
        client->disconnect();
        return false;
    }
    linkUp = true;
    st = State::Connected;
    readDeviceName();
    return true;
}

void linkWorker(void*) {
    attempt = openLink() ? LinkAttempt::Ready : LinkAttempt::Failed;
    vTaskDelete(nullptr);
}

bool connectSaved() {
    if (!remoteScanStop()) return false;
    st = State::Connecting;
    if (!client) {
        client = BLEDevice::createClient();
        if (!client) return false;
        client->setClientCallbacks(&clientCallbacks);
    }
    // Only this worker uses the client. The owner waits for completion before
    // changing credentials, handling another command or touching the client.
    hrHeardMs = 0;
    attempt = LinkAttempt::Connecting;
    if (xTaskCreate(linkWorker, "hr-link", 6144, nullptr, 1, nullptr) != pdPASS) {
        noteError(BLE_HS_ENOMEM);
        return false;
    }
    uint32_t start = millis();
    uint32_t nextCheck = start;
    bool cancelSent = false, resetSent = false;
    for (;;) {
        LinkAttempt state = attempt;
        if (state == LinkAttempt::Ready || state == LinkAttempt::Failed) break;
        uint32_t now = millis();
        if (state == LinkAttempt::Discovering || receiver::cancelConnect(now - start, wantBackgroundScan(), blePaused())) {
            if (ble_gap_conn_active()) {
                if (!cancelSent) {
                    int rc = ble_gap_conn_cancel();
                    if (!rc) ++cancelled;
                    else if (rc != BLE_HS_EALREADY) noteError(rc);
                    cancelSent = true;
                }
                // A stuck controller may not complete cancellation. Reset
                // only the host, never delete a task with live GAP callbacks.
                if (!resetSent && !blePaused() && now - start >= CONNECT_TIMEOUT_MS + 1000) {
                    ++resets;
                    ble_hs_sched_reset(BLE_HS_ECONTROLLER);
                    resetSent = true;
                }
            } else if (blePaused()) {
                remoteScanStop();
            } else if (wantBackgroundScan() && (int32_t)(now - nextCheck) >= 0) {
                remoteScanStart();
                remoteScanWatchdog();
                nextCheck = now + 200;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    if (wantBackgroundScan()) remoteScanStart();
    if (attempt == LinkAttempt::Failed) {
        ++errors;
        Serial.printf("[hr] link failed after %lu ms\n", (unsigned long)(millis() - start));
        return false;
    }
    return true;
}

void dropLink() {
    if (client && client->isConnected()) client->disconnect();
    linkUp = false;
    bpm = 0;
}

void task(void*) {
    bool bleUp = false, bleFailed = false;
    uint32_t nextTry = 0, retryMs = RETRY_MIN_MS;
    int fails = 0, silentChecks = 0;
    for (;;) {
        if (blePaused()) {
            watchdog.suspend(millis());
            Pause request = pauseState.load();
            if (request == Pause::ScanRequested || request == Pause::ExclusiveRequested) {
                bool stopped = !bleUp || (remoteScanStop() && !ble_gap_conn_active());
                // A pending GAP connect and an established strap link are different.
                // Only the BLE owner may disconnect the latter. Keep its saved pairing.
                if (stopped && request == Pause::ExclusiveRequested && client && client->isConnected()) {
                    client->disconnect();
                    uint32_t start = millis();
                    while (client->isConnected() && pauseState == request && millis() - start < 2500)
                        vTaskDelay(pdMS_TO_TICKS(25));
                    stopped = !client->isConnected();
                    if (stopped) {
                        linkUp = false;
                        bpm = rrMs = 0;
                        st = saved ? State::Lost : State::Off;
                        nextTry = millis();
                        retryMs = RETRY_MIN_MS;
                    }
                }
                pauseState.compare_exchange_strong(request, stopped ? Pause::Stopped : Pause::Failed);
            }
            vTaskDelay(pdMS_TO_TICKS(25));
            continue;
        }
        Cmd c = cmd.exchange(Cmd::None);
        if (c != Cmd::None) {
            dropLink();
            if (c == Cmd::Forget) {
                store("", 0, "");
                st = State::Off;
                Serial.println("[hr] sensor forgotten");
            }
            if (c == Cmd::Pair) bleFailed = false;
            nextTry = millis();
            retryMs = RETRY_MIN_MS;
            fails = 0;
        }
        bool pairRemote = remote::takePairRequest();
        if (pairRemote) bleFailed = false;

        if (!bleUp && !bleFailed && (c == Cmd::Pair || pairRemote || saved || wantBackgroundScan())) {
            bleUp = BLEDevice::init("OpenRowCoach");
            bleFailed = !bleUp;
            if (bleFailed) {
                Serial.println("[hr] ERR Bluetooth did not start");
                st = State::Off;
                pairingNow = false;
            }
        }

        if (pairRemote) {
            remote::pairBegin();
            if (bleUp && remoteScanStart()) {
                Serial.println("[remote] press the button now");
                uint32_t t0 = millis();
                while (!remote::pairFound() && !blePaused() && millis() - t0 < REMOTE_PAIR_MS)
                    vTaskDelay(pdMS_TO_TICKS(50));
                remoteScanStop();
            }
            remote::pairEnd();
        }

        if (c == Cmd::Pair && bleUp) {
            st = State::Scanning;
            found = scanFor(PAIR_SCAN_S, false);
            if (!found) {
                Serial.println("[hr] no heart rate sensor found");
                st = saved ? State::Lost : State::Off;
            }
            pairingNow = false;
        }

        if (blePaused()) continue;
        if (oarctl::pending()) {
            // Lend the scanner to exactly one worker. Keep any established HR
            // link alive, but do not reconnect/reset the host during maintenance.
            watchdog.suspend(millis());
            oarctl::service(bleUp && ble_hs_synced(), [] { return remoteScanStart(); }, remoteScanStop);
            watchdog.suspend(millis());
            if (bleUp && wantBackgroundScan()) remoteScanStart();
            continue;
        }
        if (bleUp && wantBackgroundScan()) remoteScanStart();

        if (saved && bleUp && ble_hs_synced()) {
            bool up = linkUp && client && client->isConnected();
            // A joint stall is handled by the scan watchdog. Don't block it
            // with a synchronous HR disconnect when the controller is silent.
            if (up && age(millis(), lastMs) > STALE_MS && !watchdog.refreshed) {
                Serial.println("[hr] no readings, reconnecting");
                dropLink();
                up = false;
            }
            if (!up) {
                if (st == State::Connected) {
                    Serial.println("[hr] connection lost");
                    st = State::Lost;
                    bpm = 0;
                    nextTry = millis();
                }
                // Do not try a blind connection at boot, after a failed scan,
                // or after a disconnect using an old advertisement.
                bool listening = wantBackgroundScan();
                if (listening && (int32_t)(millis() - nextTry) >= 0 && age(millis(), hrHeardMs) > HR_HEARD_MS) {
                    if (st != State::Scanning) st = State::Lost;
                    if (++silentChecks >= SILENT_CHECKS_BEFORE_RESCAN && savedName[0]) {
                        silentChecks = 0;
                        st = State::Scanning;
                        scanFor(RESCAN_S, true);
                        st = State::Lost;
                        remoteScanStart();
                    }
                    nextTry = millis() + 1000;
                } else if ((int32_t)(millis() - nextTry) >= 0) {
                    silentChecks = 0;
                    if (!listening && fails >= FAILS_BEFORE_RESCAN && savedName[0]) {
                        st = State::Scanning;
                        scanFor(RESCAN_S, true);
                    }
                    if (blePaused()) continue;
                    bool linked = connectSaved();
                    if (linked) {
                        char n[24];
                        portENTER_CRITICAL(&nameMux);
                        strlcpy(n, savedName, sizeof(n));
                        portEXIT_CRITICAL(&nameMux);
                        Serial.printf("[hr] connected to '%s'\n", n);
                        fails = 0;
                        retryMs = RETRY_MIN_MS;
                    } else {
                        fails++;
                        st = State::Lost;
                        nextTry = millis() + retryMs;
                        retryMs = min(retryMs * 2, RETRY_MAX_MS);
                    }
                }
            }
        }
        if (bleUp && wantBackgroundScan()) {
            remoteScanStart();
            remoteScanWatchdog();
        } else if (bleUp) {
            watchdog.suspend(millis());
            remoteScanStop();
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

#endif  // !SIM_MODE

}  // namespace

void begin() {
#if SIM_MODE
    setName("SIM HR");
    saved = true;
    st = State::Connected;
#else
    loadSaved();
    if (saved) {
        char n[24];
        strlcpy(n, savedName, sizeof(n));
        Serial.printf("[hr] saved sensor '%s', connecting\n", n);
    }
    xTaskCreate(task, "hr", 6144, nullptr, 1, nullptr);
#endif
}

void startPairing() {
#if !SIM_MODE
    found = false;
    pairingNow = true;
    cmd = Cmd::Pair;
#endif
}

void forget() {
#if !SIM_MODE
    saved = false;
    setName("");
    cmd = Cmd::Forget;
#endif
}

bool hasSaved() { return saved; }

bool pairing() { return pairingNow; }

bool pairFound() { return found; }

bool pauseForWifi(bool exclusive) {
#if !SIM_MODE
    if (oarctl::busy()) return false;
    const Pause request = exclusive ? Pause::ExclusiveRequested : Pause::ScanRequested;
    pauseState = request;
    uint32_t start = millis();
    while (pauseState == request && millis() - start < REMOTE_PAIR_MS + 2000) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    if (pauseState != Pause::Stopped) {
        Serial.printf("[radio] BLE pause %s\n", pauseState == Pause::Failed ? "failed" : "timed out");
        resumeAfterWifi();
        return false;
    }
#endif
    return true;
}

void resumeAfterWifi() { pauseState = Pause::Running; }

Diagnostics diagnostics() {
    return {scanning, adverts, retained, errors, lastError, refreshes, resets, cancelled};
}

Snapshot get() {
    Snapshot s;
#if SIM_MODE
    // Follows the simulated rate with a 20 s lag: about 110 bpm at 20 spm, 170 bpm at 32 spm.
    float rate = sim::rateSpm(board::nowS() - 20.0);
    bpm = (int)lroundf(110.0f + (rate - 20.0f) * 5.0f);
    rrMs = 60000 / bpm;
    lastMs = millis();
#endif
    s.state = st;
    s.ageMs = millis() - lastMs;
    s.bpm = s.state == State::Connected && s.ageMs < STALE_MS ? bpm.load() : 0;
    s.rrMs = s.bpm ? rrMs.load() : 0;
    portENTER_CRITICAL(&nameMux);
    strlcpy(s.name, savedName, sizeof(s.name));
    portEXIT_CRITICAL(&nameMux);
    return s;
}

const char* stateName(State s) {
    switch (s) {
        case State::Off: return "off";
        case State::Scanning: return "scanning";
        case State::Connecting: return "connecting";
        case State::Connected: return "connected";
        case State::Lost: return "lost";
    }
    return "?";
}

}  // namespace hr
