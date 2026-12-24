#include "oar_control.h"

#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <esp_random.h>
#include <mbedtls/platform_util.h>

#include "ble_receiver.h"
#include "logger.h"
#include "metrics.h"
#include "net.h"
#include "oar_cache.h"
#include "oar_client.h"
#include "oar_package.h"
#include "oars.h"
#include "ota.h"

namespace oarctl {
namespace {
using namespace oarwire;

// Not part of the "oars" namespace: that namespace is backed up on SD.
// A seat reassignment does not change a stick's authorization.
struct Credential {
    uint64_t hardware = 0;
    uint8_t key[KEY_SIZE]{};
    ~Credential() { mbedtls_platform_zeroize(key, sizeof(key)); }
};

enum class Storage { Read, Write, Remove };
bool credential(uint16_t id, Storage op, Credential& value) {
    Preferences prefs;
    char name[5];
    oarproto::idText(id, name);
    if (!prefs.begin("oar-keys", op == Storage::Read)) return false;
    if (op == Storage::Remove) return prefs.remove(name);
    if (op == Storage::Write) return prefs.putBytes(name, &value, sizeof(value)) == sizeof(value);
    return prefs.getBytesLength(name) == sizeof(value) &&
           prefs.getBytes(name, &value, sizeof(value)) == sizeof(value);
}

struct Address {
    uint8_t bytes[6]{}, type = 0;
    uint32_t seen = 0;
};
struct Sensor {
    uint16_t id = 0;
    Address addr;
    View state;
};
Sensor sensors[oars::MAX_SENSORS];
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
struct Guard {
    Guard() { portENTER_CRITICAL(&mux); }
    ~Guard() { portEXIT_CRITICAL(&mux); }
};

// Caller holds mux. The mapping is frozen while a job owns the radio.
Sensor* find(uint16_t id) {
    if (id)
        for (auto& s : sensors) if (s.id == id) return &s;
    return nullptr;
}

enum class Phase { Idle, Queued, Working, Done };
std::atomic<Phase> phase{Phase::Idle};
std::atomic<bool> cancelled{false};
std::atomic<uint16_t> current{0};
struct Job {
    Action action = Action::Status;
    uint8_t hz = 0;
    Sensor* targets[oars::MAX_SENSORS]{};
    int count = 0;
    bool (*startScan)() = nullptr;
    bool (*stopScan)() = nullptr;
    char version[24]{};
};
Job job;

void report(Sensor& s, const char* text, bool failed = false, bool finished = false) {
    Guard lock;
    strlcpy(s.state.message, text, sizeof(s.state.message));
    s.state.failed = failed;
    s.state.busy = !finished;
}

bool queue(const uint16_t* ids, int n, Action action, uint8_t hz) {
#if SIM_MODE
    return false;
#else
    if (!ids || n < 1 || n > oars::MAX_SENSORS || busy() || oars::pairingSeat() >= 0 ||
        ota::busy() || net::transferring() || net::setupActive() || net::scanning()) return false;
    if (action == Action::Rate && hz != 20 && hz != 30 && hz != 40) return false;
    const auto cache = oarcache::view();
    if (cache.busy || (action == Action::Update && !cache.ready)) return false;
    if ((action == Action::Update || action == Action::Shutdown) &&
        (metrics::view().state == metrics::State::Running || logger::sessionOpen())) return false;
    Guard lock;
    if (busy()) return false;
    job = {};
    job.action = action;
    job.hz = hz;
    strlcpy(job.version, cache.cached, sizeof(job.version));
    for (int i = 0; i < n; ++i) {
        Sensor* s = find(ids[i]);
        if (!s || (action != Action::Unlink && !s->state.capable)) return false;
        if (s->state.linked == (action == Action::Link)) return false;
        for (int j = 0; j < i; ++j) if (s == job.targets[j]) return false;
        job.targets[i] = s;
    }
    job.count = n;
    for (int i = 0; i < n; ++i) {
        auto& state = job.targets[i]->state;
        state.busy = true;
        state.failed = false;
        state.percent = 0;
        strlcpy(state.message, "Queued", sizeof(state.message));
    }
    cancelled = false;
    phase = Phase::Queued;
    return true;
#endif
}

#if !SIM_MODE
// Stop scanning only for GAP connection initiation. While waiting for
// approval, transferring or rebooting, keep receiving the other seats.
const char* connectTo(Sensor& s, uint32_t timeout = 2500) {
    if (!job.startScan()) return "Cannot start Bluetooth scan";
    Address target;
    uint32_t start = millis();
    while (!cancelled) {
        {
            Guard lock;
            if (s.state.capable && receiver::age(millis(), s.addr.seen) < oars::ONLINE_MS) {
                target = s.addr;
                s.addr.seen = 0;  // require a new advert after disconnect
                break;
            }
        }
        if (millis() - start >= timeout) return "Stick offline - wake it and retry";
        delay(25);
    }
    if (cancelled) return "Cancelled";
    if (!job.stopScan()) return "Cannot pause Bluetooth scan";
    bool ok = oarclient::connect(target.bytes, target.type);
    job.startScan();
    if (ok) return nullptr;
    return *oarclient::error() ? oarclient::error() : "Connection failed";
}

void publish(Sensor& s, const Reply& r) {
    Guard lock;
    auto& v = s.state;
    v.known = true;
    v.calibration = r.calibration;
    v.ota = !r.calibration && r.ota;
    v.battery = r.battery > 100 ? -1 : r.battery;
    v.hz = r.hz;
    strlcpy(v.version, r.version, sizeof(v.version));
    strlcpy(v.recorder, r.recorder, sizeof(v.recorder));
}

// Authenticate before issuing a request. The first connection after
// enrollment may only query identity, never change settings or firmware.
const char* exchange(Sensor& s, Credential& cred, Action action, Reply& reply) {
    if (!cred.hardware && action != Action::Status) return "Refresh stick identity first";
    if (!oarclient::secure(cred.key)) return "Authentication failed - check link";
    Request req{action, s.id, job.hz, esp_random()};
    auto& stream = oarclient::channel();
    if (cancelled || !stream.send(&req, sizeof(req)) || !stream.receive(&reply, sizeof(reply)))
        return "No acknowledgement - refresh status";
    if (!matches(req, reply, cred.hardware)) return "Wrong sensor or unexpected reply";
    if (!cred.hardware) {
        cred.hardware = reply.hardware;
        if (!credential(s.id, Storage::Write, cred)) return "Cannot save stick identity";
    }
    publish(s, reply);
    return reply.error[0] ? reply.error : nullptr;
}

const char* enroll(Sensor& s, Credential& cred) {
    if (auto err = connectTo(s)) return err;
    report(s, "Compare the numbers on both screens");
    esp_fill_random(cred.key, sizeof(cred.key));
    if (!oarclient::enroll(cred.key)) return "Link failed - check approval or unlink on stick";
    if (!credential(s.id, Storage::Write, cred)) return "Cannot save key - unlink on stick";
    {
        Guard lock;
        s.state.linked = true;
    }
    oarclient::disconnect();
    report(s, "Checking identity");
    return nullptr;
}

// Keep response buffers alive until the outcome has been copied to the UI.
struct Session {
    Credential cred;
    Reply reply{};
    Ack ack{};
    bool fileOpen = false;

    ~Session() {
        oarclient::disconnect();
        if (fileOpen) oarcache::close();
    }

    const char* acknowledge(uint32_t expected) {
        if (!oarclient::channel().receive(&ack, sizeof(ack))) return "Transfer interrupted - refresh before retry";
        if (accepted(ack, expected)) return nullptr;
        ack.error[sizeof(ack.error) - 1] = 0;
        return ack.error[0] ? ack.error : "Unexpected transfer offset";
    }

    const char* install(Sensor& s) {
        report(s, "Verifying SD package");
        oarpkg::Header header{};
        fileOpen = oarcache::open(header);
        if (!fileOpen || strcmp(header.version, job.version)) return "Package missing or changed - download again";
        if (auto err = connectTo(s)) return err;
        if (auto err = exchange(s, cred, Action::Update, reply)) return err;
        const auto tab = metrics::view();
        if (!canInstall(!reply.calibration, reply.ota, tab.battery, reply.battery,
                        tab.state == metrics::State::Running || logger::sessionOpen()))
            return "Check firmware type, recording and both batteries (25% min)";
        if (!oarpkg::newer(header.version, reply.version)) return "No newer compatible version";
        report(s, "Installing");
        auto& stream = oarclient::channel();
        if (cancelled || !stream.send(&header, sizeof(header))) return "Cannot send update header";
        if (auto err = acknowledge(0)) return err;
        uint8_t data[CHUNK];
        for (uint32_t offset = 0; offset < header.size;) {
            if (offset % (32 * CHUNK) == 0) {
                auto live = metrics::view();
                if (!canInstall(!reply.calibration, reply.ota, live.battery, reply.battery,
                                live.state == metrics::State::Running || logger::sessionOpen()))
                    return "Transfer stopped - check Tab5 battery and recording";
            }
            size_t n = min((size_t)(header.size - offset), CHUNK);
            if (cancelled || !oarcache::read(data, n)) return "Cannot read SD package";
            if (!stream.send(&offset, sizeof(offset)) || !stream.send(data, n)) return "Transfer interrupted";
            offset += n;
            if (auto err = acknowledge(offset)) return err;
            Guard lock;
            s.state.percent = (int)(99ULL * offset / header.size);
        }
        oarclient::disconnect();
        report(s, "Waiting for restart");
        {
            Guard lock;
            s.addr.seen = 0;
        }
        if (connectTo(s, 20000)) return "Restart not confirmed - refresh status";
        if (auto err = exchange(s, cred, Action::Status, reply)) return err;
        if (strcmp(reply.version, header.version)) return "Version mismatch - possible rollback";
        Guard lock;
        s.state.percent = 100;
        return nullptr;
    }

    const char* execute(Sensor& s) {
        if (job.action == Action::Link) {
            if (auto err = enroll(s, cred)) return err;
        } else if (!credential(s.id, Storage::Read, cred)) return "Link this stick first";
        if (job.action == Action::Update) return install(s);
        if (auto err = connectTo(s)) return err;
        return exchange(s, cred, job.action == Action::Link ? Action::Status : job.action, reply);
    }
};

void worker(void*) {
    for (int i = 0; i < job.count; ++i) {
        auto& s = *job.targets[i];
        if (cancelled) {
            report(s, "Cancelled", true, true);
            continue;
        }
        current = s.id;
        report(s, "Connecting");
        Session session;
        auto err = session.execute(s);
        const char* success = job.action == Action::Shutdown ? "Shutdown acknowledged" :
                              job.action == Action::Update ? "Updated and verified" :
                              job.action == Action::Link ? "Linked" : "Confirmed";
        if (err && cancelled) err = "Cancelled - refresh status";
        report(s, err ? err : success, err != nullptr, true);
        current = 0;
    }
    phase = Phase::Done;
    vTaskDelete(nullptr);
}
#endif
}  // namespace

void assign(int slot, uint16_t id) {
    Credential cred;
    bool linked = id && credential(id, Storage::Read, cred);
    Guard lock;
    sensors[slot] = {};
    sensors[slot].id = id;
    sensors[slot].state.linked = linked;
}

void observe(int slot, const uint8_t* addr, uint8_t type, bool capable) {
    if (!addr) return;
    Guard lock;
    Sensor& s = sensors[slot];
    memcpy(s.addr.bytes, addr, 6);
    s.addr.type = type;
    s.addr.seen = millis();
    s.state.capable = capable;
}

View view(uint16_t id) {
    Guard lock;
    auto s = find(id);
    return s ? s->state : View{};
}

bool busy() { return phase != Phase::Idle; }
bool pending() { return phase == Phase::Queued; }
bool installing() { return busy() && job.action == Action::Update; }
bool blocksRecording() { return installing() || (busy() && job.action == Action::Shutdown); }

bool request(uint16_t id, Action action, uint8_t hz) { return queue(&id, 1, action, hz); }
bool update(const uint16_t* ids, int n) { return queue(ids, n, Action::Update, 0); }

void cancel() {
    cancelled = true;
#if !SIM_MODE
    if (current) oarclient::cancel();
#endif
}
int code(uint16_t id) {
#if !SIM_MODE
    if (id && id == current && job.action == Action::Link) return oarclient::code();
#endif
    return -1;
}
void confirm(uint16_t id) {
#if !SIM_MODE
    if (code(id) >= 0 && !cancelled) oarclient::confirm();
#endif
}

void service(bool radioReady, bool (*scanStart)(), bool (*scanStop)()) {
#if !SIM_MODE
    phase = Phase::Working;
    job.startScan = scanStart;
    job.stopScan = scanStop;
    if (job.action == Action::Unlink) {
        auto& s = *job.targets[0];
        Credential cred;
        if (!credential(s.id, Storage::Remove, cred)) report(s, "Cannot remove link", true, true);
        else {
            Guard lock;
            bool capable = s.state.capable;
            s.state = {};
            s.state.capable = capable;
            strlcpy(s.state.message, "Unlinked here - also unlink on stick", sizeof(s.state.message));
        }
    } else if (radioReady && xTaskCreate(worker, "oar-link", 12288, nullptr, 1, nullptr) == pdPASS) {
        while (phase != Phase::Done) delay(20);
    } else {
        for (int i = 0; i < job.count; ++i)
            report(*job.targets[i], radioReady ? "Not enough memory" : "Bluetooth unavailable", true, true);
    }
    phase = Phase::Idle;
#endif
}
}  // namespace oarctl
