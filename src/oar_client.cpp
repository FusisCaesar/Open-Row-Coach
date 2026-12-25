#include "oar_client.h"
#include "i18n.h"

#if !SIM_MODE
#include <Arduino.h>
#include <host/ble_hs.h>
#include <nimble/ble.h>
#include "oar_wire.h"

namespace oarclient {
namespace {

constexpr uint32_t CONNECT_MS = 6000, GATT_MS = 4000, PAIR_MS = 30000;
constexpr uint16_t NONE = BLE_HS_CONN_HANDLE_NONE;

// Never wait, call into the radio or run mbedTLS under this lock. The only
// Channel calls in callbacks are its bounded buffer copy and atomic abort.
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
struct Guard {
    Guard() { portENTER_CRITICAL(&mux); }
    ~Guard() { portEXIT_CRITICAL(&mux); }
};

oarwire::Channel stream;
enum class Mode { Discovering, Ready, Pairing, Key, Tls };

// NimBLE can return an old callback even after a connection handle is reused.
// The opaque argument is a generation, never a pointer to worker stack data.
uintptr_t generation = 0;
struct Session {
    void* tag = nullptr;
    bool connecting = false, connected = false, closing = false;
    const char* failure = nullptr;
    int failureCode = 0;
    Mode mode = Mode::Discovering;
    uint16_t conn = NONE, first = 0, last = 0, enroll = 0, rx = 0, tx = 0, txEnd = 0, cccd = 0;
    ble_uuid_any_t serviceId{}, enrollId{}, rxId{}, txId{};
    int result = -1, number = -1, ack = -1;
    bool confirmed = false, encrypted = false;

    bool accepts(uint16_t h, void* arg) const {
        return arg == tag && connected && !closing && !failure && h == conn;
    }

    bool fail(const char* why, int status = 0) {
        if (!failure) {
            failure = why;
            failureCode = status;
        }
        number = -1;
        if (mode == Mode::Tls) stream.abort();
        return false;
    }
} s;

// The radio owner excludes other links until disconnect() restores these
// host-wide settings. Never distribute persistent keys, even on peer request.
struct Security {
    uint8_t io, oob, bonding, mitm, sc, scOnly, ours, theirs;

    void apply() {
        auto& c = ble_hs_cfg;
        io = c.sm_io_cap;
        oob = c.sm_oob_data_flag;
        bonding = c.sm_bonding;
        mitm = c.sm_mitm;
        sc = c.sm_sc;
        scOnly = c.sm_sc_only;
        ours = c.sm_our_key_dist;
        theirs = c.sm_their_key_dist;
        c.sm_bonding = 0;
        c.sm_our_key_dist = c.sm_their_key_dist = 0;
    }

    void numericComparison() const {
        auto& c = ble_hs_cfg;
        c.sm_io_cap = BLE_SM_IO_CAP_DISP_YES_NO;
        c.sm_oob_data_flag = 0;
        c.sm_mitm = c.sm_sc = c.sm_sc_only = 1;
    }

    void restore() const {
        auto& c = ble_hs_cfg;
        c.sm_io_cap = io;
        c.sm_oob_data_flag = oob;
        c.sm_bonding = bonding;
        c.sm_mitm = mitm;
        c.sm_sc = sc;
        c.sm_sc_only = scOnly;
        c.sm_our_key_dist = ours;
        c.sm_their_key_dist = theirs;
    }
} security;

bool fail(const char* why, int status = 0) {
    Guard lock;
    return s.fail(why, status);
}

template<class Predicate>
bool waitFor(Predicate ready, uint32_t timeout, const char* why) {
    uint32_t start = millis();
    for (;;) {
        {
            Guard lock;
            if (s.failure) return false;
            if (ready()) return true;
            if (millis() - start >= timeout) return s.fail(why);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void notification(const ble_gap_event& event, void* arg) {
    const auto& n = event.notify_rx;
    uint8_t data[BLE_ATT_MTU_MAX];
    uint16_t len = 0;
    bool valid = n.om && !n.indication && !ble_hs_mbuf_to_flat(n.om, data, sizeof(data), &len) && len;
    Guard lock;
    if (!s.accepts(n.conn_handle, arg) || !s.tx || n.attr_handle != s.tx) return;
    if (s.mode == Mode::Key && s.ack < 0) {
        s.ack = valid && len == 1 && data[0] == 1 ? 1 : 0;
    } else if (s.mode == Mode::Tls && (!valid || !stream.feed(data, len))) {
        s.fail(i18n::pick("Invalid sensor data", "Ongeldige sensorgegevens"));
    }
}

int gap(ble_gap_event* event, void* arg) {
    if (event->type == BLE_GAP_EVENT_NOTIFY_RX) {
        notification(*event, arg);
        return 0;
    }
    if (event->type == BLE_GAP_EVENT_REPEAT_PAIRING) return BLE_GAP_REPEAT_PAIRING_IGNORE;
    if (event->type == BLE_GAP_EVENT_CONNECT) {
        {
            Guard lock;
            if (arg == s.tag && s.connecting) {
                s.connecting = false;
                if (event->connect.status) {
                    if (!s.closing) s.fail(i18n::pick("Sensor connection failed", "Sensorverbinding mislukt"));
                    return 0;
                }
                s.conn = event->connect.conn_handle;
                s.connected = true;
                if (!s.closing) return 0;
            }
        }
        // A successful connect may have crossed a cancel or timeout.
        if (!event->connect.status) ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        return 0;
    }

    Guard lock;
    if (arg != s.tag || !s.connected) return 0;
    if (event->type == BLE_GAP_EVENT_DISCONNECT && event->disconnect.conn.conn_handle == s.conn) {
        s.connected = false;
        if (!s.closing) s.fail(i18n::pick("Sensor disconnected", "Sensorverbinding verbroken"), event->disconnect.reason);
        return 0;
    }
    if (s.closing || s.failure) return 0;
    if (event->type == BLE_GAP_EVENT_PASSKEY_ACTION && event->passkey.conn_handle == s.conn) {
        const auto& p = event->passkey.params;
        if (s.mode != Mode::Pairing || s.number >= 0 || s.confirmed ||
            p.action != BLE_SM_IOACT_NUMCMP || p.numcmp > 999999) {
            s.fail(i18n::pick("Numeric comparison required", "Codevergelijking vereist"));
        } else {
            s.number = (int)p.numcmp;
        }
    } else if (event->type == BLE_GAP_EVENT_ENC_CHANGE && event->enc_change.conn_handle == s.conn) {
        if (event->enc_change.status || s.mode != Mode::Pairing || !s.confirmed) {
            s.fail(i18n::pick("Encryption failed", "Versleuteling mislukt"), event->enc_change.status);
        } else {
            s.encrypted = true;
        }
    } else if (event->type == BLE_GAP_EVENT_PARING_COMPLETE &&
               event->pairing_complete.conn_handle == s.conn) {
        if (event->pairing_complete.status) s.fail(i18n::pick("Sensor pairing failed", "Sensor koppelen mislukt"), event->pairing_complete.status);
    }
    return 0;
}

// One outstanding GATT procedure. Handles are published to the worker on
// EDONE and never changed again. A timeout poisons this entire session.
int mtuDone(uint16_t h, const ble_gatt_error* e, uint16_t, void* arg) {
    Guard lock;
    if (s.accepts(h, arg)) s.result = e->status;
    return 0;
}

int writeDone(uint16_t h, const ble_gatt_error* e, ble_gatt_attr*, void* arg) {
    Guard lock;
    if (s.accepts(h, arg)) s.result = e->status;
    return 0;
}

int service(uint16_t h, const ble_gatt_error* e, const ble_gatt_svc* svc, void* arg) {
    Guard lock;
    if (!s.accepts(h, arg)) return BLE_HS_EDONE;
    if (e->status) {
        s.result = e->status == BLE_HS_EDONE ? 0 : e->status;
    } else if (svc && !s.first) {
        s.first = svc->start_handle;
        s.last = svc->end_handle;
    }
    return 0;
}

int characteristic(uint16_t h, const ble_gatt_error* e, const ble_gatt_chr* chr, void* arg) {
    Guard lock;
    if (!s.accepts(h, arg)) return BLE_HS_EDONE;
    if (e->status) {
        s.result = e->status == BLE_HS_EDONE ? 0 : e->status;
    } else if (chr) {
        // TX's descriptors end just before the next characteristic, which
        // need not be one of ours. Never subscribe to another value's CCCD.
        if (s.tx && chr->def_handle > s.tx && chr->def_handle <= s.txEnd) s.txEnd = chr->def_handle - 1;
        const auto* id = &chr->uuid.u;
        if (!ble_uuid_cmp(id, &s.enrollId.u) && (chr->properties & BLE_GATT_CHR_PROP_WRITE)) {
            s.enroll = chr->val_handle;
        } else if (!ble_uuid_cmp(id, &s.rxId.u) && (chr->properties & BLE_GATT_CHR_PROP_WRITE_NO_RSP)) {
            s.rx = chr->val_handle;
        } else if (!ble_uuid_cmp(id, &s.txId.u) && (chr->properties & BLE_GATT_CHR_PROP_NOTIFY)) {
            s.tx = chr->val_handle;
            s.txEnd = s.last;
        }
    }
    return 0;
}

int descriptor(uint16_t h, const ble_gatt_error* e, uint16_t value, const ble_gatt_dsc* d, void* arg) {
    Guard lock;
    if (!s.accepts(h, arg)) return BLE_HS_EDONE;
    if (e->status) {
        s.result = e->status == BLE_HS_EDONE ? 0 : e->status;
    } else if (d && value == s.tx && ble_uuid_u16(&d->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) {
        s.cccd = d->handle;
    }
    return 0;
}

bool completed(int rc, const char* why) {
    if (rc) return fail(why, rc);
    if (!waitFor([] { return s.result >= 0; }, GATT_MS, why)) return false;
    Guard lock;
    if (s.result) return s.fail(why, s.result);
    s.result = -1;
    return !s.failure;
}

bool open(const uint8_t* addr, uint8_t type) {
    if (!addr || !ble_hs_synced()) return fail(i18n::pick("Bluetooth unavailable", "Bluetooth niet beschikbaar"));
    if (ble_uuid_from_str(&s.serviceId, oarwire::SERVICE) || ble_uuid_from_str(&s.enrollId, oarwire::ENROLL) ||
        ble_uuid_from_str(&s.rxId, oarwire::RX) || ble_uuid_from_str(&s.txId, oarwire::TX)) {
        return fail(i18n::pick("Invalid sensor UUID", "Ongeldige sensor-UUID"));
    }
    ble_addr_t peer{};
    peer.type = type;
    memcpy(peer.val, addr, sizeof(peer.val));
    {
        Guard lock;
        if (s.failure) return false;
        s.connecting = true;
    }
    if (ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &peer, CONNECT_MS, nullptr, gap, s.tag)) {
        Guard lock;
        s.connecting = false;
        return s.fail(i18n::pick("Cannot connect to sensor", "Geen verbinding met sensor"));
    }
    if (!waitFor([] { return s.connected; }, CONNECT_MS + 500, i18n::pick("Sensor connection timeout", "Sensor reageert niet"))) return false;
    const uint16_t h = s.conn;
    if (!completed(ble_gattc_exchange_mtu(h, mtuDone, s.tag), i18n::pick("MTU exchange failed", "MTU-uitwisseling mislukt"))) return false;
    if (!completed(ble_gattc_disc_svc_by_uuid(h, &s.serviceId.u, service, s.tag), i18n::pick("Service discovery failed", "Diensten zoeken mislukt")))
        return false;
    if (!s.first || s.first >= s.last) return fail(i18n::pick("Sensor service missing", "Sensordienst ontbreekt"));
    if (!completed(ble_gattc_disc_all_chrs(h, s.first, s.last, characteristic, s.tag), i18n::pick("Discovery failed", "Zoeken mislukt")))
        return false;
    if (!s.enroll || !s.rx || !s.tx || s.tx >= s.txEnd) return fail(i18n::pick("Sensor characteristics missing", "Sensorkenmerken ontbreken"));
    if (!completed(ble_gattc_disc_all_dscs(h, s.tx, s.txEnd, descriptor, s.tag), i18n::pick("TX discovery failed", "TX zoeken mislukt")))
        return false;
    if (!s.cccd) return fail(i18n::pick("Sensor TX descriptor missing", "TX-descriptor van sensor ontbreekt"));
    const uint8_t enable[] = {1, 0};
    if (!completed(ble_gattc_write_flat(h, s.cccd, enable, sizeof(enable), writeDone, s.tag), i18n::pick("Subscribe failed", "Aanmelden mislukt")))
        return false;
    Guard lock;
    s.mode = Mode::Ready;
    return !s.failure;
}

bool sendPacket(const uint8_t* data, size_t len) {
    uint32_t start = millis();
    for (;;) {
        {
            Guard lock;
            if (s.failure || !s.connected || s.closing || s.mode != Mode::Tls) return false;
        }
        int rc = ble_gattc_write_no_rsp_flat(s.conn, s.rx, data, len);
        if (!rc) return true;
        if ((rc != BLE_HS_EBUSY && rc != BLE_HS_ENOMEM && rc != BLE_HS_EAGAIN) || millis() - start >= 1000)
            return fail(i18n::pick("Sensor write failed", "Schrijven naar sensor mislukt"));
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

bool choose(Mode mode, const uint8_t* key) {
    Guard lock;
    if (s.failure) return false;
    if (!key || !s.connected || s.mode != Mode::Ready) return s.fail(i18n::pick("New sensor link required", "Koppel de sensor opnieuw"));
    s.mode = mode;
    return true;
}

}  // namespace

bool connect(const uint8_t* addr, uint8_t type) {
    {
        Guard lock;
        if (s.tag) return s.fail(i18n::pick("Sensor link busy", "Sensorverbinding bezet"));
        s = Session{};
        if (!++generation) ++generation;
        s.tag = reinterpret_cast<void*>(generation);
    }
    security.apply();
    if (open(addr, type)) return true;
    disconnect();
    return false;
}

bool enroll(const uint8_t* key) {
    if (!choose(Mode::Pairing, key)) return false;
    const uint16_t h = s.conn;
    if (ble_att_mtu(h) < oarwire::KEY_SIZE + 3) return fail(i18n::pick("MTU too small for linking", "MTU te klein om te koppelen"));
    security.numericComparison();
    int rc = ble_gap_security_initiate(h);
    if (rc) return fail(i18n::pick("Cannot start pairing", "Koppelen starten mislukt"), rc);
    if (!waitFor([] { return s.confirmed; }, PAIR_MS, i18n::pick("Comparison timed out", "Vergelijken duurde te lang"))) return false;
    ble_sm_io io{};
    io.action = BLE_SM_IOACT_NUMCMP;
    io.numcmp_accept = 1;
    rc = ble_sm_inject_io(h, &io);
    if (rc) return fail(i18n::pick("Comparison failed", "Vergelijken mislukt"), rc);
    if (!waitFor([] { return s.encrypted; }, PAIR_MS, i18n::pick("Pairing timed out", "Koppelen duurde te lang"))) return false;
    ble_gap_conn_desc desc{};
    const auto& sec = desc.sec_state;
    rc = ble_gap_conn_find(h, &desc);
    if (rc) return fail(i18n::pick("Cannot read security state", "Beveiligingsstatus lezen mislukt"), rc);
    if (!sec.encrypted || !sec.authenticated || sec.bonded || sec.key_size != 16)
        return fail(i18n::pick("Unauthenticated sensor", "Sensoridentiteit niet bevestigd"));
    {
        Guard lock;
        if (s.failure) return false;
        // The notification can precede the ATT write response.
        s.mode = Mode::Key;
    }
    if (!completed(ble_gattc_write_flat(h, s.enroll, key, oarwire::KEY_SIZE, writeDone, s.tag), i18n::pick("Link write failed", "Koppeling schrijven mislukt")))
        return false;
    if (!waitFor([] { return s.ack >= 0; }, GATT_MS, i18n::pick("No link confirmation", "Koppeling niet bevestigd"))) return false;
    return s.ack == 1 || fail(i18n::pick("Link rejected", "Koppeling geweigerd"));
}

bool secure(const uint8_t* key) {
    if (!choose(Mode::Tls, key)) return false;
    uint16_t mtu = ble_att_mtu(s.conn);
    if (mtu < 23 || !stream.begin(false, key, sendPacket, mtu - 3)) return fail(i18n::pick("TLS setup failed", "TLS instellen mislukt"));
    if (!stream.handshake()) return fail(i18n::pick("Sensor authentication failed", "Sensoridentiteit controleren mislukt"));
    Guard lock;
    return !s.failure;
}

oarwire::Channel& channel() { return stream; }

int code() {
    Guard lock;
    return s.number;
}

void confirm() {
    Guard lock;
    if (s.number < 0) return;
    s.number = -1;
    s.confirmed = true;
}

void cancel() {
    Guard lock;
    if (s.tag && !s.closing) s.fail(i18n::pick("Cancelled", "Geannuleerd"));
}

const char* error() {
    // Only the radio worker consumes this text. Format outside the GAP lock.
    static char detail[80];
    const char* why;
    int status;
    {
        Guard lock;
        why = s.failure;
        status = s.failureCode;
    }
    if (!why) return "";
    if (!status) return why;
    snprintf(detail, sizeof(detail), "%s (0x%x)", why, unsigned(status));
    return detail;
}

void disconnect() {
    bool tls;
    {
        Guard lock;
        if (!s.tag) return;
        s.closing = true;
        s.number = -1;
        tls = s.mode == Mode::Tls;
    }
    uint32_t start = millis();
    uint32_t retry = 0;
    for (;;) {
        bool pending;
        uint16_t h;
        {
            Guard lock;
            if (!s.connecting && !s.connected) break;
            pending = s.connecting;
            h = s.conn;
        }
        uint32_t elapsed = millis() - start;
        if (elapsed >= 1500) {
            // As in the HR worker, recover a genuinely stuck controller
            // before handing back the radio. A late event alone is harmless.
            if (pending ? ble_gap_conn_active() : !ble_gap_conn_find(h, nullptr))
                ble_hs_sched_reset(BLE_HS_ECONTROLLER);
            break;
        }
        if (elapsed >= retry) {
            if (pending) ble_gap_conn_cancel();
            else ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
            retry = elapsed + 500;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    // No callback can touch the stream after closing is set, including
    // a delayed disconnect from a previous use of this connection handle.
    if (tls) stream.reset();
    security.restore();
    Guard lock;
    s.tag = nullptr;
    s.connected = s.connecting = false;
}

}  // namespace oarclient
#endif  // !SIM_MODE
