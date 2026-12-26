#pragma once

// Minimal assertions for the host tests that run for real (not as constexpr checks).
#include <stdio.h>

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failed++;                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

#define TEST_DONE()                                                          \
    (printf("%d checks, %d failed\n", g_checks, g_failed), g_failed ? 1 : 0)
