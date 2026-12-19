// Compile with C++17 -fsyntax-only.
#include "../src/ota_version.h"

static_assert(ota::isNewer("1.12.0", "1.11.0"));
static_assert(ota::isNewer("v1.12.0", "1.11.0"));
static_assert(ota::isNewer("2.0.0", "1.99.99"));
static_assert(ota::isNewer("1.11.1", "1.11.0"));
static_assert(!ota::isNewer("1.11.0", "1.11.0"));
static_assert(!ota::isNewer("1.10.9", "1.11.0"));
static_assert(!ota::isNewer("dev-abc1234", "1.11.0"));
static_assert(ota::isNewer("1.12.0", "0.0.0-dev"));
