#pragma once

#include <Print.h>
#include <Stream.h>
#include <stdint.h>

#include "session_sync.h"

namespace logger {

// Oar and raw streams are opened lazily, on their first line: a session without oar sensors or raw
// logging has no such file. Everything before Oars is opened when the session starts. Raw must stay last.
enum class Stream : uint8_t { Strokes = 0, Seconds, Laps, Info, Oars, OarLive, OarDiag, Raw, Count };

bool begin();
bool sdReady();

// The next session's files are named from this, then it is cleared.
// Spaces become underscores, and " race" is added, so a segment "Tromp - S2"
// is stored as Tromp_-_S2_race. Without race the name stays as it is (a training's own name).
// Empty leaves the session unnamed.
void setSessionLabel(const char* name, bool race = true);

// Returns the session number, or -1 when no SD card is available.
int startSession();
void endSession(const session_sync::Intent& intent = {});
bool sessionOpen();
bool closing();
int sessionNumber();

void setRawEnabled(bool on);
bool rawActive();

// Non-blocking; lines are dropped (and counted) if the queue is full.
void write(Stream s, const char* line);
uint32_t dropped();
bool diagnosticError();

// Waits until everything queued so far, including the end of a session, is written and flushed to the card.
// Call it before a restart or power off. False if the logger did not finish within timeoutMs.
bool flushAll(uint32_t timeoutMs);

// Lists the session files with sizes and their first `headLines` lines, plus any maps in /map.
void listFiles(Print& out, int headLines);

// Receives `size` raw bytes from `in` and writes them to `path` on the SD card,
// creating parent directories. Verifies the CRC32 and reports progress/result to
// `out`. Refuses while a session is open. Returns true on success.
bool receiveFile(::Stream& in, const char* path, uint32_t size, uint32_t expectCrc, Print& out);

// Sends a file from the SD card to `io` in CRC-checked chunks driven by the host
// (see tools/fetch.py). Refuses while a session is open.
bool sendFile(::Stream& io, const char* path);

// Erases the card: one FAT32 partition over the whole card. Restart afterwards to remount.
bool formatCard(Print& out);

}  // namespace logger
