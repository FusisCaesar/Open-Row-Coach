#pragma once

#include <Arduino.h>
#include <atomic>
#include <esp_random.h>
#include <mbedtls/ssl.h>
#include "oar_wire.h"

namespace oarwire {

// One TLS stream per temporary connection. Only the worker calls mbedTLS;
// the GAP task supplies ciphertext through feed() and signals disconnect.
// GATT delivers ordered fragments. On overflow, timeout or dropped fragments
// fail the session rather than attempting to resynchronize ciphertext.
class Channel {
    using Sender = bool (*)(const uint8_t*, size_t);
    Sender transmit = nullptr;
    size_t mtu = 0;
    mbedtls_ssl_context ssl{};
    mbedtls_ssl_config config{};
    uint8_t buffer[4096];
    size_t head = 0, count = 0;
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    std::atomic<bool> stopped{false};
    uint32_t started = 0;

    static int randomBytes(void*, unsigned char* data, size_t n) {
        esp_fill_random(data, n);
        return 0;
    }

    bool active() const { return !stopped && millis() - started < 20000; }

    static int writeBio(void* context, const unsigned char* data, size_t n) {
        auto& c = *static_cast<Channel*>(context);
        size_t len = n < c.mtu ? n : c.mtu;
        if (!c.active() || !c.transmit(data, len)) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        return (int)len;
    }

    static int readBio(void* context, unsigned char* data, size_t n) {
        auto& c = *static_cast<Channel*>(context);
        while (c.active()) {
            portENTER_CRITICAL(&c.lock);
            size_t len = n < c.count ? n : c.count;
            size_t contiguous = sizeof(c.buffer) - c.head;
            if (len > contiguous) len = contiguous;
            memcpy(data, c.buffer + c.head, len);
            c.head = (c.head + len) % sizeof(c.buffer);
            c.count -= len;
            portEXIT_CRITICAL(&c.lock);
            if (len) return (int)len;
            vTaskDelay(1);
        }
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }

    bool transfer(const uint8_t* out, uint8_t* in, size_t n) {
        started = millis();
        while (n && active()) {
            int rc = out ? mbedtls_ssl_write(&ssl, out, n) : mbedtls_ssl_read(&ssl, in, n);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (rc <= 0) return false;
            if (out) out += rc;
            else in += rc;
            n -= rc;
        }
        return !n;
    }

public:
    bool begin(bool server, const uint8_t* key, Sender sendPacket, uint16_t packetSize) {
        if (!key || !sendPacket || packetSize < 20 || stopped) return false;
        transmit = sendPacket;
        mtu = packetSize;
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&config);
        if (mbedtls_ssl_config_defaults(&config, server ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) return false;
        static const int suites[] = {MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256, 0};
        static const unsigned char identity[] = "oar-control-v1";
        mbedtls_ssl_conf_max_tls_version(&config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_min_tls_version(&config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_ciphersuites(&config, suites);
        mbedtls_ssl_conf_rng(&config, randomBytes, nullptr);
        if (mbedtls_ssl_conf_psk(&config, key, KEY_SIZE, identity, sizeof(identity) - 1) ||
            mbedtls_ssl_setup(&ssl, &config)) return false;
        mbedtls_ssl_set_bio(&ssl, this, writeBio, readBio, nullptr);
        return true;
    }

    bool feed(const uint8_t* bytes, size_t n) {
        portENTER_CRITICAL(&lock);
        if (n > sizeof(buffer) - count) stopped = true;
        if (!stopped) {
            size_t at = (head + count) % sizeof(buffer);
            size_t first = sizeof(buffer) - at;
            if (first > n) first = n;
            memcpy(buffer + at, bytes, first);
            memcpy(buffer, bytes + first, n - first);
            count += n;
        }
        portEXIT_CRITICAL(&lock);
        return !stopped;
    }

    bool handshake() {
        started = millis();
        while (active()) {
            int rc = mbedtls_ssl_handshake(&ssl);
            if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) return rc == 0;
        }
        return false;
    }
    bool send(const void* data, size_t n) { return transfer(static_cast<const uint8_t*>(data), nullptr, n); }
    bool receive(void* data, size_t n) { return transfer(nullptr, static_cast<uint8_t*>(data), n); }
    void abort() { stopped = true; }
    void reset() {
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&config);
        portENTER_CRITICAL(&lock);
        head = count = 0;
        stopped = false;
        portEXIT_CRITICAL(&lock);
    }
};
}  // namespace oarwire
