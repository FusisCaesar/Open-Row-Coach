#pragma once

#include <stddef.h>
#include <stdint.h>

// Analysis-app account login (email + 6-digit code) and Wi-Fi session upload.
// All network I/O runs on a background FreeRTOS task so the UI stays responsive.
namespace cloud {

void begin();

bool isSignedIn();
void email(char* out, size_t len);
void serverUrl(char* out, size_t len);
void setServerUrl(const char* url);

// Queue background operations. Return false if another operation is already running.
bool requestCode(const char* email);
bool verifyCode(const char* email, const char* code);
bool logout();
bool uploadSession(int number);

bool isUploaded(int number);
bool busy();
int uploadingNumber();  // session number currently uploading, or -1
int progressPct();      // 0..100 while uploading
uint32_t generation();  // bumps whenever state, progress, or status changes
void status(char* out, size_t len, bool& isError);

}  // namespace cloud
