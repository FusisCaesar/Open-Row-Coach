#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <string_view>

#if defined(OAR_PUBLIC_KEY_HEX) && !defined(OAR_CALIBRATION)
#include <mbedtls/ecdsa.h>
#include <mbedtls/sha256.h>
#endif

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

namespace oarpkg {

// tools/sign_oar.py signs the first 68 bytes verbatim. Both MCUs are
// little-endian; the ECDSA scalars alone are encoded big-endian.
#pragma pack(push, 1)
struct Header {
    char magic[4];
    uint8_t format, target, layout, protocol;
    uint32_t size;
    char version[24];
    uint8_t sha256[32];
    uint8_t signature[64];
};
#pragma pack(pop)
static_assert(offsetof(Header, signature) == 68 && sizeof(Header) == 132);
constexpr uint32_t MAX_SIZE = 0x330000;  // default_8MB.csv: each OTA app slot

namespace detail {
// Canonical stable releases only. Bound both the input length and each
// component; version strings can originate on SD or on another device.
inline constexpr bool stable(const char* s, uint32_t (&parts)[3]) {
    if (!s) return false;
    size_t length = 0;
    while (length < sizeof(Header::version) && s[length]) ++length;
    if (length == sizeof(Header::version)) return false;
    for (int i = 0; i < 3; ++i) {
        if (*s < '0' || *s > '9' || (*s == '0' && s[1] >= '0' && s[1] <= '9')) return false;
        uint32_t value = 0;
        do {
            unsigned digit = *s++ - '0';
            if (value > (UINT32_MAX - digit) / 10) return false;
            value = value * 10 + digit;
        } while (*s >= '0' && *s <= '9');
        parts[i] = value;
        if (i < 2 && *s++ != '.') return false;
    }
    return !*s;
}
}  // namespace detail

inline constexpr bool newer(const char* candidate, const char* current) {
    uint32_t a[3]{}, b[3]{};
    if (!current || !detail::stable(candidate, a)) return false;
    std::string_view installed(current);
    if (installed == "dev" || installed == "0.0.0-dev") return true;
    if (!detail::stable(current, b)) return false;
    for (int i = 0; i < 3; ++i)
        if (a[i] != b[i]) return a[i] > b[i];
    return false;
}

#if defined(OAR_PUBLIC_KEY_HEX) && !defined(OAR_CALIBRATION)
inline constexpr bool configured() { return sizeof(OAR_PUBLIC_KEY_HEX) == 131; }

inline bool verify(const Header& h) {
    uint32_t parts[3];
    // Format 1, StickS3, standard 8 MB dual-slot layout, control service v1.
    if (!configured() || memcmp(h.magic, "OARP", 4) || h.format != 1 || h.target != 1 ||
        h.layout != 1 || h.protocol != 1 || h.size < 36 || h.size > MAX_SIZE ||
        !detail::stable(h.version, parts)) return false;
    for (size_t i = strlen(h.version) + 1; i < sizeof(h.version); ++i)
        if (h.version[i]) return false;

    // The version scripts validate and lowercase the uncompressed X9.62 point.
    uint8_t key[65]{};
    for (size_t i = 0; i < sizeof(key) * 2; ++i) {
        char c = OAR_PUBLIC_KEY_HEX[i];
        if (c >= '0' && c <= '9') key[i / 2] = (key[i / 2] << 4) | (c - '0');
        else if (c >= 'a' && c <= 'f') key[i / 2] = (key[i / 2] << 4) | (c - 'a' + 10);
        else return false;
    }
    uint8_t digest[32];
    if (key[0] != 4 || mbedtls_sha256(reinterpret_cast<const uint8_t*>(&h), offsetof(Header, signature),
                                      digest, 0) != 0) return false;
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_mpi r, s;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    bool ok = mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_ecp_point_read_binary(&group, &point, key, sizeof(key)) == 0 &&
              mbedtls_ecp_check_pubkey(&group, &point) == 0 &&
              mbedtls_mpi_read_binary(&r, h.signature, 32) == 0 &&
              mbedtls_mpi_read_binary(&s, h.signature + 32, 32) == 0 &&
              mbedtls_ecdsa_verify(&group, digest, sizeof(digest), &point, &r, &s) == 0;
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    return ok;
}
#else
inline constexpr bool configured() { return false; }
inline bool verify(const Header&) { return false; }
#endif

}  // namespace oarpkg
