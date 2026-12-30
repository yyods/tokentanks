// CMakeLists.txt puts this in front of every file of libssh. It is made for computers with much memory, and here all of that
// comes from the PSRAM, because the chip's own memory is scarce (BOARD.md, known fault 7). free() works for both.
#pragma once
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

static inline char *psram_copy(const char *text, size_t size)
{
    char *const copy = heap_caps_malloc(size + 1, MALLOC_CAP_SPIRAM);
    if (copy) memcpy(copy, text, size), copy[size] = '\0';
    return copy;
}

#define malloc(size) heap_caps_malloc(size, MALLOC_CAP_SPIRAM)
#define calloc(n, size) heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM)
#define realloc(old, size) heap_caps_realloc(old, size, MALLOC_CAP_SPIRAM)
#define strdup(text) psram_copy(text, strlen(text))
#define strndup(text, most) psram_copy(text, strnlen(text, most))
