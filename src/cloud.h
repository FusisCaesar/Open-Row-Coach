#pragma once

#include <stddef.h>
#include <stdint.h>

// Device account login (email + 6-digit code) and Wi-Fi session upload.
// All network I/O runs on a background FreeRTOS task so the UI stays responsive.
namespace cloud {

void begin();

bool isSignedIn();
void email(char* out, size_t len);
// Device greeting, initially taken from the verified profile. Edits stay on this Tab5.
constexpr size_t OWNER_MAX = 60;
void ownerName(char* out, size_t len);
bool setOwnerName(const char* name);
void serverUrl(char* out, size_t len);
void setServerUrl(const char* url);

// Queue background operations. Return false if another operation is already running.
bool requestCode(const char* email);
bool verifyCode(const char* email, const char* code);
bool logout();
bool uploadSession(int number);
// Compare a snapshot of the scanned SD recordings against the signed-in
// owner's sessions, including uploads made through the browser.
bool checkSessions();
void cancelCheck();  // stop waiting for a network if the dashboard is opened
bool sessionCheckInterrupted();  // previous boot reset during the radio operation
// Only a completed, successful check can supply a batch.
int pendingUploads();
int uploadConflicts();
bool uploadPending();
void stopAfterCurrent();
void forgetSession(int number);

bool isUploaded(int number);
bool busy();
int uploadingNumber();  // session number currently uploading, or -1
int progressPct();      // 0..100 while uploading
uint32_t generation();  // bumps whenever state, progress, or status changes
void status(char* out, size_t len, bool& isError);

}  // namespace cloud
