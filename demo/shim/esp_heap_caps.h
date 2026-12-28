#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define MALLOC_CAP_SPIRAM 0x400
#define MALLOC_CAP_8BIT 0x4
#define MALLOC_CAP_INTERNAL 0x800
#define MALLOC_CAP_DMA 0x8

inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline void* heap_caps_calloc(size_t c, size_t n, uint32_t) { return calloc(c, n); }
inline void* heap_caps_realloc(void* p, size_t n, uint32_t) { return realloc(p, n); }
inline void heap_caps_free(void* p) { free(p); }
inline size_t heap_caps_get_free_size(uint32_t) { return 64u << 20; }
inline size_t heap_caps_get_largest_free_block(uint32_t) { return 32u << 20; }
