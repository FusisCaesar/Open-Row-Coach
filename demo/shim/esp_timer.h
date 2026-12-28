#pragma once
#include <stdint.h>

#include "demo_clock.h"

inline int64_t esp_timer_get_time() { return (int64_t)demo::nowUs(); }
