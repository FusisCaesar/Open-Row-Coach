// Stand-ins for everything that needs a network: Wi-Fi, the analysis account, OTA, map downloads, map
// tiles and the oar sensor updater. The demo is offline, so each one reports "nothing happening".
#include <string.h>

#include "cloud.h"
#include "map_job.h"
#include "net.h"
#include "oar_cache.h"
#include "oar_control.h"
#include "ota.h"
#include "tiles.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-dev"
#endif

namespace net {
void begin() {}
void reserveBootCheck() {}
bool transferring() { return false; }
bool connect(const char*, const char*, Print&) { return false; }
void disconnect() {}
void cancelDisconnect() {}
void forget() {}
bool hasStoredNetwork() { return false; }
int storedCount() { return 0; }
bool isStored(const char*) { return false; }
const char* storedSsid() { return ""; }
void beginScan() {}
void watchScan(bool) {}
bool scanning() { return false; }
uint32_t scanGeneration() { return 0; }
int apCount() { return 0; }
const Ap* ap(int) { return nullptr; }
void loop(Print&) {}
State state() { return State::Off; }
bool connected() { return false; }
const char* ssid() { return ""; }
void startSetup(Print&) {}
void stopSetup() {}
bool setupActive() { return false; }
bool setupClosing() { return false; }
const char* setupName() { return ""; }
}  // namespace net

namespace cloud {
void begin() {}
bool isSignedIn() { return false; }
void email(char* out, size_t len) { if (len) out[0] = 0; }
void ownerName(char* out, size_t len) { if (len) out[0] = 0; }
bool setOwnerName(const char*) { return false; }
void serverUrl(char* out, size_t len) { if (len) out[0] = 0; }
void setServerUrl(const char*) {}
StravaInfo stravaInfo() { return {}; }
bool stravaAction(const char*) { return false; }
bool refreshStravaHistory() { return false; }
bool stravaHistoryPending() { return false; }
session_sync::StravaState stravaSession(int, uint32_t, char* message, size_t len, bool* stored) {
    if (message && len) message[0] = 0;
    if (stored) *stored = false;
    return session_sync::StravaState::Unknown;
}
bool sendToStrava(int, uint32_t, uint32_t) { return false; }
void pollStrava(bool) {}
session_sync::Intent recordingStarted() { return {}; }
void recordingClosed(int, const session_sync::Intent&, bool) {}
bool requestCode(const char*) { return false; }
bool verifyCode(const char*, const char*) { return false; }
bool logout() { return false; }
bool uploadSession(int) { return false; }
bool checkSessions() { return false; }
void cancelCheck() {}
bool sessionCheckInterrupted() { return false; }
int pendingUploads() { return 0; }
int uploadConflicts() { return 0; }
int pendingList(int*, int) { return 0; }
bool uploadPending() { return false; }
bool uploadSelected(const int*, int) { return false; }
void stopAfterCurrent() {}
void forgetSession(int) {}
bool isUploaded(int) { return false; }
bool busy() { return false; }
int uploadingNumber() { return -1; }
int progressPct() { return 0; }
uint32_t generation() { return 0; }
void status(char* out, size_t len, bool& isError) {
    if (len) out[0] = 0;
    isError = false;
}
int teamCount() { return 0; }
const TeamPicker* teamPicker(const UploadMeta&) {
    static TeamPicker none;
    return &none;
}
bool hasContext() { return false; }
UploadMeta uploadMeta() { return {}; }
void setUploadMeta(const UploadMeta&) {}
}  // namespace cloud

namespace ota {
void begin() {}
const char* currentVersion() { return FW_VERSION; }
bool updateAvailable() { return false; }
void availableVersion(char* out, size_t len) { if (len) out[0] = 0; }
int noteCount() { return 0; }
void note(int, char* out, size_t len) { if (len) out[0] = 0; }
int installedNoteCount() { return 0; }
void installedNote(int, char* out, size_t len) { if (len) out[0] = 0; }
bool installedNotesPending() { return false; }
void markNotesSeen() {}
bool check() { return false; }
void checkWhileConnected() {}
bool install() { return false; }
bool verifyDownload() { return false; }
bool reinstall() { return false; }
bool rollback() { return false; }
bool hasPrevious() { return false; }
bool busy() { return false; }
bool installing() { return false; }
bool writing() { return false; }
int progressPct() { return 0; }
uint32_t generation() { return 0; }
void status(char* out, size_t len, bool& isError) {
    if (len) out[0] = 0;
    isError = false;
}
}  // namespace ota

namespace mapjob {
bool start(const char*, double, double, double, double, char* why, size_t whyLen) {
    if (why && whyLen) strlcpy(why, "Offline demo", whyLen);
    return false;
}
Status status() { return {}; }
bool busy() { return false; }
bool takeCompleted() { return false; }
void pathFor(const char* name, char* out, size_t n) { snprintf(out, n, "/map/%s.rmap", name); }
}  // namespace mapjob

namespace tiles {
void begin() {}
void beginFrame() {}
void lock() {}
void unlock() {}
const uint16_t* get(int, int, int) { return nullptr; }
uint32_t version() { return 0; }
void clear() {}
}  // namespace tiles

namespace oarcache {
View view() { return {}; }
void download() {}
void begin() {}
void checkWhileConnected() {}
bool open(oarpkg::Header&) { return false; }
bool read(uint8_t*, size_t) { return false; }
void close() {}
}  // namespace oarcache

namespace oarctl {
View view(uint16_t) { return {}; }
bool busy() { return false; }
bool installing() { return false; }
bool blocksRecording() { return false; }
bool request(uint16_t, Action, uint8_t) { return false; }
bool refresh(const uint16_t*, int) { return false; }
bool update(const uint16_t*, int) { return false; }
void cancel() {}
int code(uint16_t) { return 0; }
void confirm(uint16_t) {}
void assign(int, uint16_t) {}
void observe(int, const uint8_t*, uint8_t, bool) {}
bool pending() { return false; }
void service(bool, bool (*)(), bool (*)()) {}
}  // namespace oarctl
