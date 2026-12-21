#pragma once

// Mirrors the app's NVS settings to /rowing/nvs_backup.bin on the SD card so
// that Wi-Fi, account login, sensors, targets, segments, and UI preferences
// survive a full flash erase or moving the SD card to another OpenRowCoach.
namespace nvs_backup {

// Call once at boot after logger::begin() and before settings/cloud/etc. begin().
// If NVS has none of our app settings yet and a valid backup exists on SD,
// restores all entries into NVS. Otherwise, if NVS has settings and no backup
// file exists yet, writes the initial backup.
void begin();

// Schedule a debounced backup write (safe to call from any task).
void markDirty();

// Call from loop() to flush any pending backup write to the SD card.
void poll();

// Immediately write all app NVS namespaces to /rowing/nvs_backup.bin.
bool save();

}  // namespace nvs_backup
