#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

typedef struct {
    bool found;               // the touch chip answers
    uint32_t longest_pause;   // ms between two reports of the chip while a finger was down
    uint32_t given_up;        // fingers that counted as lifted only because the chip had gone silent
    int64_t by_hand;          // when a real finger last touched the glass, in microseconds since the start
    int64_t lifted;           // when a finger was last lifted, also a simulated one
} touch_status_t;

void touch_start(lv_display_t *screen); // without a touch chip, the panel goes on without touch
void touch_get_status(touch_status_t *out);

// Debug commands: finger 0|1 <x> <y>, lift 0|1. From here on, such a finger works like a real one.
const char *touch_command(const char *line);
