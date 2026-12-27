// Compile with C++17 -fsyntax-only.
#include "../src/ota_version.h"
#include "../src/oar_package.h"
#include "../src/oar_wire.h"

static_assert(ota::isNewer("1.12.0", "1.11.0"));
static_assert(ota::isNewer("v1.12.0", "1.11.0"));
static_assert(ota::isNewer("2.0.0", "1.99.99"));
static_assert(ota::isNewer("1.11.1", "1.11.0"));
static_assert(!ota::isNewer("1.11.0", "1.11.0"));
static_assert(!ota::isNewer("1.10.9", "1.11.0"));
static_assert(!ota::isNewer("dev-abc1234", "1.11.0"));
static_assert(ota::isNewer("1.12.0", "0.0.0-dev"));
static_assert(!ota::parseVersion("999999999999.1.1").valid);
constexpr auto sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static_assert(ota::validManifest("1.21.2", sha, 3000000, 6553600));
static_assert(!ota::validManifest("dev", sha, 3000000, 6553600));
static_assert(!ota::validManifest("1.21.2", "bad", 3000000, 6553600));
static_assert(!ota::validManifest("1.21.2", sha, 6553601, 6553600));
static_assert(!ota::validManifest("1.21.2", sha, 32.5, 6553600));
static_assert(!ota::completeDownload(-1, 0, 0));
static_assert(!ota::completeDownload(200, 0, 0));
static_assert(!ota::completeDownload(200, 122, 123));
static_assert(ota::completeDownload(200, 123, 123));
static_assert(!ota::canWrite(true, 100) && !ota::canWrite(false, 19));
static_assert(!ota::canWrite(false, -1) && ota::canWrite(false, -2) && ota::canWrite(false, 20));

using namespace oarwire;
static_assert(canInstall(true, true, 25, 25, false));
static_assert(canInstall(true, true, -2, 80, false));  // USB-powered Tab5
static_assert(!canInstall(true, true, -1, 80, false));
static_assert(!canInstall(true, true, 24, 80, false));
static_assert(!canInstall(true, true, 80, 24, false));
static_assert(!canInstall(true, true, 80, 255, false));
static_assert(!canInstall(false, true, 80, 80, false));
static_assert(!canInstall(true, false, 80, 80, false));
static_assert(!canInstall(true, true, 80, 80, true));
static_assert(accepted(Ack{CHUNK, ""}, CHUNK));
static_assert(!accepted(Ack{CHUNK, ""}, CHUNK * 2));
static_assert(!accepted(Ack{0, "Wrong layout"}, 0));
static_assert(!accepted(Ack{CHUNK, "Write failed"}, CHUNK));

// The signed stick channel is stricter than the tablet's legacy version parser.
static_assert(oarpkg::newer("1.12.0", "1.11.9"));
static_assert(oarpkg::newer("1.12.0", "dev"));
static_assert(!oarpkg::newer("1.12.0", "1.12.0"));
static_assert(!oarpkg::newer("1.11.9", "1.12.0"));
static_assert(!oarpkg::newer("1.12.0-rc1", "1.11.9"));
static_assert(!oarpkg::newer("01.12.0", "1.11.9"));
static_assert(!oarpkg::newer("4294967296.0.0", "dev"));
static_assert(!oarpkg::newer("1.12.0", "bad"));
