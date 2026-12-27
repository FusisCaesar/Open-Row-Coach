#pragma once

#include <stddef.h>
#include <stdint.h>

// On-device HTTPS OTA firmware updates from GitHub Pages (ota.json + <variant>.firmware.bin).
// All network and flash I/O runs on a background FreeRTOS task so the UI stays responsive.
namespace ota {

// Confirm the running OTA slot is healthy (cancels bootloader rollback on first clean boot).
void begin();

const char* currentVersion();
bool updateAvailable();
void availableVersion(char* out, size_t len);
int noteCount();
void note(int index, char* out, size_t len);
int installedNoteCount();
void installedNote(int index, char* out, size_t len);
bool installedNotesPending();
void markNotesSeen();

// Queue a background check (connects Wi-Fi if needed via net::Transfer).
bool check();
// Check synchronously while Wi-Fi is already connected (called by cloud::checkSessions).
void checkWhileConnected();

// Queue a background download + SHA-256 verify + flash + restart.
bool install();
bool verifyDownload();  // COM diagnostic: download + checksum only, never writes a slot
bool reinstall();       // verified offline copy of this exact build to the other slot
bool rollback();        // validate and select the previous local firmware
bool hasPrevious();

bool busy();
bool installing();
bool writing();         // true while erasing/writing the OTA flash slot (UI should stay static)
int progressPct();      // 0..100 while downloading/flashing
uint32_t generation();  // bumps whenever state, progress, or status changes
void status(char* out, size_t len, bool& isError);

}  // namespace ota
