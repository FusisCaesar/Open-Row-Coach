#pragma once

#include "oar_commands.h"
#include "oar_package.h"
#include "oar_tls.h"

#ifndef OAR_CALIBRATION
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

// Override Arduino's weak C hook. Otherwise initArduino confirms the image
// before either the IMU or the GATT service has been started.
extern "C" bool verifyRollbackLater() { return true; }
#endif

namespace oarupdate {
#ifdef OAR_CALIBRATION
inline bool available() { return false; }
#else
static bool trial = false;

inline void beginTrial() {
    esp_ota_img_states_t state;
    trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
            state == ESP_OTA_IMG_PENDING_VERIFY;
}

inline void testBoot(uint32_t elapsed, unsigned goodSamples, bool radioReady) {
    if (!trial) return;
    if (goodSamples >= 10 && radioReady) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            trial = false;
            return;
        }
    } else if (elapsed < 10000) return;
    Serial.println("[oar] OTA self-test failed; reverting");
    esp_ota_mark_app_invalid_rollback_and_reboot();
    ESP.restart();  // a pending image must never continue after a failed check
}

inline const esp_partition_t* inactiveSlot() {
    const auto* running = esp_ota_get_running_partition();
    const auto* next = esp_ota_get_next_update_partition(nullptr);
    if (!running || !next || next->address == running->address || next->size != oarpkg::MAX_SIZE ||
        running->size != oarpkg::MAX_SIZE) return nullptr;
    return next;
}

inline bool available() {
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    return oarpkg::configured() && !trial && inactiveSlot();
#else
    return false;
#endif
}

// The worker owns this transfer and all flash handles. The loop publishes
// battery readings and can stop a transfer without waiting for flash or TLS.
struct Transfer {
    oarwire::Channel& channel;
    const std::atomic<bool>& cancelled;
    const std::atomic<uint8_t>& battery;
    std::atomic<int>& percent;
    uint8_t buf[oarwire::CHUNK];

    bool ack(uint32_t offset, const char* error = nullptr) {
        oarwire::Ack a{};
        a.offset = offset;
        if (error) snprintf(a.error, sizeof(a.error), "%s", error);
        return channel.send(&a, sizeof(a)) && !error;
    }

    // Hash exactly the signed byte range from flash, not just the data that
    // arrived over Bluetooth or the ESP image's own (different) digest.
    bool matches(const esp_partition_t* slot, const oarpkg::Header& h) {
        mbedtls_sha256_context sha;
        uint8_t digest[32];
        mbedtls_sha256_init(&sha);
        bool ok = mbedtls_sha256_starts(&sha, 0) == 0;
        for (uint32_t at = 0; ok && at < h.size; at += sizeof(buf)) {
            size_t n = oarcmd::chunkLength(at, at, h.size);
            ok = !cancelled && esp_partition_read(slot, at, buf, n) == ESP_OK &&
                 mbedtls_sha256_update(&sha, buf, n) == 0;
            if (!(at % 65536)) vTaskDelay(1);
        }
        ok = ok && mbedtls_sha256_finish(&sha, digest) == 0 && !memcmp(digest, h.sha256, sizeof(digest));
        mbedtls_sha256_free(&sha);
        return ok;
    }

    // True means the boot partition has changed. Even if the last notification
    // is lost, reboot and let the Tab verify the running version on reconnect.
    bool install() {
        percent = 0;
        oarpkg::Header h{};
        if (!channel.receive(&h, sizeof(h))) return false;
        const auto* slot = inactiveSlot();
        if (!oarpkg::verify(h)) return ack(0, "Invalid signed package");
        if (!oarpkg::newer(h.version, FW_VERSION)) return ack(0, "Not a newer release");
        if (!slot || !h.size || h.size > slot->size) return ack(0, "Wrong app layout");
        if (cancelled || !oarcmd::enoughBattery(battery)) return ack(0, "Cancelled or low battery");
        esp_ota_handle_t handle;
        if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK)
            return ack(0, "Cannot open inactive slot");

        uint32_t at = 0;
        while (at < h.size) {
            uint32_t offset;
            if (cancelled || !ack(at) || !channel.receive(&offset, sizeof(offset))) {
                esp_ota_abort(handle);
                return false;
            }
            size_t n = oarcmd::chunkLength(offset, at, h.size);
            if (!n || !channel.receive(buf, n) || cancelled || !oarcmd::enoughBattery(battery) ||
                esp_ota_write(handle, buf, n) != ESP_OK) {
                esp_ota_abort(handle);
                return ack(at, !n ? "Unexpected offset" : !oarcmd::enoughBattery(battery) ?
                           "Stick battery low" : "Transfer or flash write failed");
            }
            at += n;
            percent = at * 99 / h.size;
        }
        if (esp_ota_end(handle) != ESP_OK || !matches(slot, h)) return ack(0, "Image verification failed");
        if (cancelled || !oarcmd::enoughBattery(battery)) return ack(0, "Cancelled or low battery");
        if (esp_ota_set_boot_partition(slot) != ESP_OK) return ack(0, "Activation failed");
        percent = 100;
        ack(at);
        return true;
    }
};
#endif
}  // namespace oarupdate
