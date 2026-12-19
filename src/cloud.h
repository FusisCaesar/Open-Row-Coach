#pragma once

#include <stddef.h>
#include <stdint.h>

// Analysis-app account login (email + 6-digit code) and Wi-Fi session upload.
// All network I/O runs on a background FreeRTOS task so the UI stays responsive.
namespace cloud {

constexpr int MAX_TEAMS = 12;
constexpr int MAX_TEAM_MEMBERS = 24;
constexpr int MAX_TEAM_BOATS = 24;
constexpr int MAX_CREW_SELECT = 16;

struct NamedItem {
    int id = 0;
    char name[40] = "";
    char extra[16] = "";  // e.g. boat class ("2x", "1x")
};

struct TeamContext {
    int id = 0;
    int clubId = 0;
    char name[40] = "";
    char clubName[40] = "";
    int memberCount = 0;
    NamedItem members[MAX_TEAM_MEMBERS]{};
    int boatCount = 0;
    NamedItem boats[MAX_TEAM_BOATS]{};
};

struct UploadMeta {
    int clubId = 0;   // 0 = none
    int teamId = 0;   // 0 = none
    int boatId = 0;   // 0 = none
    int crewCount = 0;
    int crewIds[MAX_CREW_SELECT]{};
};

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

// Cached teams/members/boats fetched from /api/upload/context during checkSessions().
int teamCount();
bool getTeam(int index, TeamContext& out);
bool hasContext();

// Selected upload metadata (persisted in NVS so repeat outings are one-tap).
UploadMeta uploadMeta();
void setUploadMeta(const UploadMeta& meta);

}  // namespace cloud
