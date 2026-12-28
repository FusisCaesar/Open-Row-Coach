#pragma once
// Host stand-in for the Arduino core: time from the demo's virtual clock, and a Serial that prints to the
// browser console.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>

#include "demo_clock.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "Print.h"
#include "Stream.h"

#ifndef PI
#define PI 3.1415926535897932384626433832795
#endif
#define TWO_PI 6.283185307179586476925286766559
#define radians(deg) ((deg) * (PI / 180.0))
#define degrees(rad) ((rad) * (180.0 / PI))
#define sq(x) ((x) * (x))
typedef uint8_t byte;

uint32_t millis();
uint32_t micros();
void delay(uint32_t ms);

class String {
public:
    String() = default;
    String(const char* s) : s_(s ? s : "") {}
    const char* c_str() const { return s_.c_str(); }
    size_t length() const { return s_.size(); }
    bool operator==(const char* o) const { return s_ == o; }

private:
    std::string s_;
};

using std::max;
using std::min;

constexpr uint32_t SERIAL_8N1 = 0x800001c;

class HardwareSerial : public Stream {
public:
    using Print::write;
    size_t write(const uint8_t* buf, size_t len) override { return fwrite(buf, 1, len, stdout); }
    void flush() override { fflush(stdout); }
    void begin(unsigned long) {}
    void begin(unsigned long, uint32_t, int, int) {}
    void end() {}
    void setRxBufferSize(size_t) {}
    void setTxTimeoutMs(uint32_t) {}
};
extern HardwareSerial Serial;
extern HardwareSerial Serial1;

class EspClass {
public:
    void restart() { demo::requestRestart(); }
    uint32_t getFreeHeap() { return 64u << 20; }
    uint32_t getFreePsram() { return 32u << 20; }
};
extern EspClass ESP;
