#pragma once

#include <NimBLEDevice.h>
#include <Preferences.h>
#include <atomic>
#include "oar_update.h"

// Single StickS3 control link. GAP callbacks publish small events, loop()
// owns buttons, NVS and the recorder, and only the worker runs TLS / OTA.
namespace oarserver {
static NimBLEServer* server;
static NimBLECharacteristic *tx, *enroll;
static Preferences* store;
static constexpr const char* KEY = "tab-key";
static uint8_t key[oarwire::KEY_SIZE], candidate[oarwire::KEY_SIZE];
static std::atomic<bool> linked{false};
static bool keyValid = false;

// Hold the handle until disconnect AND worker exit. A local destructive
// action reserves the same slot so an incoming connection cannot race it.
constexpr int FREE = -1, RESERVED = -2;
static std::atomic<int> owner{FREE};
inline bool busy() { return owner >= 0; }
struct LocalAction {
    bool held;
    LocalAction() {
        int expected = FREE;
        held = owner.compare_exchange_strong(expected, RESERVED);
    }
    ~LocalAction() { if (held) owner = FREE; }
};

inline bool forget() {
    if (!linked || !store->remove(KEY)) return false;
    memset(key, 0, sizeof(key));
    linked = keyValid = false;
    return true;
}

enum Phase { Waiting, Compare, Approved, Authenticated, Saving, Rejected, Transport };
enum Finish { Pending, Close, Shutdown, Restart };
static std::atomic<Phase> phase{Waiting};
static std::atomic<Finish> finish{Pending};
static std::atomic<bool> subscribed{false}, cancelled{false}, disconnected{false};
static std::atomic<int> percent{-1};
static std::atomic<uint8_t> battery{255};
static uint32_t pin;
static std::atomic<uint32_t> deadline{0};
static uint16_t packetSize;
static oarwire::Channel channel;
static oarwire::Request request;
static oarwire::Reply reply;
static std::atomic<bool> commandPending{false}, running{false};

inline void cancel() {
    cancelled = true;
    channel.abort();
}

struct Callbacks : NimBLEServerCallbacks, NimBLECharacteristicCallbacks {
    void onConnect(NimBLEServer* s, NimBLEConnInfo& info) override {
        int expected = FREE;
        if (!owner.compare_exchange_strong(expected, RESERVED)) {
            s->disconnect(info);
            return;
        }
        deadline = millis() + 15000;
        owner = info.getConnHandle();
    }

    void onDisconnect(NimBLEServer*, NimBLEConnInfo& info, int) override {
        if (owner != info.getConnHandle()) return;
        cancel();
        disconnected = true;
    }

    // Only LE Secure Connections numeric comparison may lead to enrollment.
    // In particular, never use NimBLE's default static passkey callbacks.
    uint32_t onPassKeyDisplay() override {
        if (busy()) cancel();
        return esp_random() % 1000000;
    }
    void onPassKeyEntry(NimBLEConnInfo& info) override {
        if (owner == info.getConnHandle()) cancel();
    }
    void onConfirmPassKey(NimBLEConnInfo& info, uint32_t number) override {
        if (owner != info.getConnHandle() || linked || cancelled || phase != Waiting || number > 999999) {
            NimBLEDevice::injectConfirmPasskey(info, false);
            if (owner == info.getConnHandle()) cancel();
            return;
        }
        pin = number;
        deadline = millis() + 30000;
        phase = Compare;
    }
    void onAuthenticationComplete(NimBLEConnInfo& info) override {
        if (owner != info.getConnHandle()) return;
        if (phase != Approved || !info.isEncrypted() || !info.isAuthenticated() ||
            info.isBonded() || info.getSecKeySize() != 16) {
            cancel();
            return;
        }
        deadline = millis() + 5000;
        phase = Authenticated;
    }
    void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo& info, uint16_t value) override {
        if (owner != info.getConnHandle()) return;
        subscribed = (value & 1) != 0;
        if (!subscribed) cancel();
    }
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
        if (owner != info.getConnHandle() || cancelled || !subscribed || finish != Pending) return;
        auto value = c->getValue();
        if (c == enroll) {
            // Do not leave the provisioned key as the GATT attribute value.
            const uint8_t blank[sizeof(candidate)]{};
            c->setValue(blank, sizeof(blank));
            if (phase == Saving || phase == Transport) return;
            if (!oarcmd::canEnroll(linked, phase == Authenticated, info.isEncrypted(), info.isAuthenticated(),
                                   info.isBonded(), info.getSecKeySize(), info.getMTU(), value.size())) {
                phase = Rejected;
                return;
            }
            memcpy(candidate, value.data(), sizeof(candidate));
            phase = Saving;
            return;
        }
        if (!linked || !keyValid || (phase != Waiting && phase != Transport) || !value.size() ||
            !channel.feed(value.data(), value.size())) {
            cancel();
            return;
        }
        if (phase == Waiting) {
            packetSize = info.getMTU() - 3;
            phase = Transport;
        }
    }
};

inline bool begin(Preferences& settings) {
    store = &settings;
    linked = store->isKey(KEY);  // corrupt storage requires local unlink too
    keyValid = linked && store->getBytes(KEY, key, sizeof(key)) == sizeof(key);
    NimBLEDevice::setSecurityAuth(false, true, true);
    ble_hs_cfg.sm_sc_only = 1;
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_YESNO);
    NimBLEDevice::setSecurityInitKey(0);
    NimBLEDevice::setSecurityRespKey(0);
    server = NimBLEDevice::createServer();
    if (!server) return false;
    static Callbacks callbacks;
    server->setCallbacks(&callbacks, false);
    server->advertiseOnDisconnect(false);
    auto* service = server->createService(oarwire::SERVICE);
    if (!service) return false;
    using P = NIMBLE_PROPERTY;
    enroll = service->createCharacteristic(oarwire::ENROLL, P::WRITE | P::WRITE_ENC | P::WRITE_AUTHEN,
                                           sizeof(candidate));
    auto* rx = service->createCharacteristic(oarwire::RX, P::WRITE | P::WRITE_NR);
    tx = service->createCharacteristic(oarwire::TX, P::NOTIFY);
    if (!enroll || !rx || !tx) return false;
    for (auto* c : {enroll, rx, tx}) c->setCallbacks(&callbacks);
    return server->start();
}

inline bool sendPacket(const uint8_t* bytes, size_t n) {
    uint32_t start = millis();
    while (!cancelled && subscribed && millis() - start < 1500) {
        if (tx->notify(bytes, n, owner.load())) return true;
        vTaskDelay(1);  // wait for controller buffers, never on the host task
    }
    return false;
}

inline Finish session() {
    if (!channel.begin(true, key, sendPacket, packetSize) || !channel.handshake() ||
        !channel.receive(&request, sizeof(request)) || cancelled) return Close;
    // Single-slot mailbox: only the loop touches the live tracker / recorder.
    commandPending = true;
    while (commandPending) vTaskDelay(1);
    if (cancelled || !channel.send(&reply, sizeof(reply)) || reply.error[0]) return Close;
    if (request.action == oarwire::Action::Shutdown) return Shutdown;
#ifndef OAR_CALIBRATION
    if (request.action == oarwire::Action::Update) {
        oarupdate::Transfer transfer{channel, cancelled, battery, percent, {}};
        if (transfer.install()) return Restart;
    }
#endif
    return Close;
}

inline void worker(void*) {
    finish = session();
    running = false;
    vTaskDelete(nullptr);
}

// Called by loop() while the link owns the radio. Wait for the Tab to
// disconnect after reading the reply; bound the drain time if it doesn't.
inline Finish poll(uint32_t now, uint8_t pct, bool approve, bool reject,
                   void (*handle)(const oarwire::Request&, oarwire::Reply&)) {
    static bool started = false, draining = false;
    static uint32_t drainAt, lastDisconnect;
    battery = pct;
    Phase state = phase;
    // Once the TLS worker starts, Channel enforces its own I/O timeouts.
    bool timeout = state != Transport && (int32_t)(now - deadline.load()) >= 0;
    if (!cancelled && finish == Pending) {
        if (reject || timeout || (approve && state == Compare)) {
            bool accept = !reject && !timeout;
            if (state == Compare) {
                auto info = server->getPeerInfoByHandle(owner.load());
                if (accept) phase = Approved;
                if (!NimBLEDevice::injectConfirmPasskey(info, accept)) accept = false;
            }
            if (!accept) cancel();
        } else if (state == Saving || state == Rejected) {
            uint8_t result = 0;
            if (state == Saving && !linked && !store->isKey(KEY) &&
                store->putBytes(KEY, candidate, sizeof(candidate)) == sizeof(candidate)) {
                memcpy(key, candidate, sizeof(key));
                keyValid = true;
                linked = true;
                result = 1;
            }
            memset(candidate, 0, sizeof(candidate));
            if (!tx->notify(&result, sizeof(result), owner.load())) cancel();
            finish = Close;
        } else if (state == Transport && !started) {
            started = running = true;
            if (xTaskCreatePinnedToCore(worker, "oar-tls", 16384, nullptr, 1, nullptr, 0) != pdPASS) {
                running = false;
                cancel();
            }
        }
    }
    if (commandPending) {
        if (!cancelled) handle(request, reply);
        commandPending = false;
    }
    if (cancelled || finish != Pending) {
        if (!draining) {
            draining = true;
            drainAt = now;
            lastDisconnect = now - 1000;
        }
        if (!disconnected && (cancelled || now - drainAt >= 1500) && now - lastDisconnect >= 500) {
            server->disconnect(owner.load());
            lastDisconnect = now;
        }
        if (disconnected && !running) {
            Finish result = finish;
            channel.reset();
            memset(candidate, 0, sizeof(candidate));
            started = draining = false;
            subscribed = cancelled = disconnected = false;
            phase = Waiting;
            percent = -1;
            finish = Pending;
            owner = FREE;  // only now may the next advertisement start
            return result;
        }
    }
    return Pending;
}
}  // namespace oarserver
