#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

class Print {
public:
    virtual ~Print() = default;
    virtual size_t write(const uint8_t* buf, size_t len) = 0;
    size_t write(uint8_t c) { return write(&c, 1); }
    size_t printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n < 0) return 0;
        return write((const uint8_t*)buf, n < (int)sizeof(buf) ? (size_t)n : sizeof(buf) - 1);
    }
    size_t print(const char* s) { return write((const uint8_t*)s, strlen(s)); }
    size_t println(const char* s = "") {
        size_t n = print(s);
        return n + write((const uint8_t*)"\n", 1);
    }
    size_t print(int v) { return printf("%d", v); }
    size_t println(int v) { return printf("%d\n", v); }
    virtual void flush() {}
};
