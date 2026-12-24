#pragma once

#include <Print.h>
#include <atomic>

// Wi-Fi through OpenRowCoach's ESP32-C6 co-processor (ESP-Hosted over SDIO), used to
// download maps. Credentials are kept in NVS. The radio stays off until asked.
namespace net {

enum class State : uint8_t { Off, Connecting, Connected, Failed };

void begin();

// Worker tasks only. Serializes heavy transfers and waits for the BLE task
// to stop scanning. Keep the guard alive until the network clients close.
class Transfer {
public:
    // Exclusive mode also drops the live HR link and closes Wi-Fi on exit
    // if this transfer brought it up. Other transfers retain their HR stream.
    enum class Mode { PauseScan, Exclusive };
    explicit Transfer(const char* name, Mode mode = Mode::PauseScan);
    ~Transfer();
    Transfer(const Transfer&) = delete;
    Transfer& operator=(const Transfer&) = delete;
    explicit operator bool() const { return acquired; }
    bool ensureConnected(const std::atomic<bool>* cancelled = nullptr);

private:
    const char* name;
    const Mode mode;
    bool acquired = false;
    bool joinedHere = false;
};

bool transferring();
void logMemory(const char* stage);

// Starts connecting to `ssid` in the background; the credentials are stored once
// it succeeds. With an empty ssid, connects to the strongest saved network in range.
// With a non-empty ssid and null pass, uses the stored password for that ssid.
bool connect(const char* ssid, const char* pass, Print& out);
void disconnect();
void cancelDisconnect();  // re-entering a Wi-Fi screen while a tile request drains
void forget();  // drop all saved networks and turn the radio off
bool hasStoredNetwork();
int storedCount();
bool isStored(const char* ssid);
const char* storedSsid();  // most recently used saved network

// Nearby access points, strongest first. beginScan turns the radio on if it was off.
struct Ap {
    char ssid[33];
    int8_t rssi;
    bool open;
};
void beginScan();
void watchScan(bool on);  // while on, scan again every few seconds
bool scanning();
uint32_t scanGeneration();  // bumps when the list changes
int apCount();
const Ap* ap(int index);

// Call from the main loop: reports the connect result, handles timeouts and
// serves the setup page.
void loop(Print& out);
State state();
bool connected();
const char* ssid();  // network being used or last used

// Setup page: OpenRowCoach opens its own open network (setupName()) and serves a page
// at http://192.168.4.1 where a phone picks the home network and enters the
// password. Stops by itself once OpenRowCoach is connected.
void startSetup(Print& out);
void stopSetup();
bool setupActive();
bool setupClosing();  // connected from the setup page; the setup network closes in a few seconds
const char* setupName();

}  // namespace net
