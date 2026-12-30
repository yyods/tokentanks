// CMakeLists.txt puts this in front of every file of esp_hosted. That driver keeps each packet in the internal memory, and it
// ends the program when there is no room left. Six quick connections at a time were enough for that, or one computer that
// fetched its program. The PSRAM has room for all packets, and the SDIO host can send from there and receive into it. It
// needs whole cache lines, and MALLOC_CAP_DMA takes care of that: without it, the host turns down every second buffer.
#pragma once
#include "esp_heap_caps.h"

#define heap_caps_aligned_alloc(align, size, caps) heap_caps_aligned_alloc(align, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA)
