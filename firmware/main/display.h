#pragma once
#include <stdbool.h>
#include <stdint.h>

// Display and LVGL. On this board the whole picture can slip sideways and stay that way until the display starts
// again (docs/development/BOARD.md). Once a second, this module measures whether the data is in step up to the
// display's own buffer. A shift behind that shows only on the glass. It can start the display alone again, in less
// than a second.

void display_start(void); // it stays dark until light_start()

// From the last pixel of a picture in memory to the first one that the display needs of the next
enum { DISPLAY_ALLOWS_US = 1040 };

typedef struct {
    bool measured;           // there was a valid measurement in the last second
    int position;            // where the picture starts, in pixels. Which value is right must be seen once:
    bool confirmed;          // a person has looked, and the picture was right
    int right_position;      // at this position
    int lowest, highest;     // positions since the display started
    uint32_t moves;          // how often the position changed
    uint32_t repairs;        // how often the display was started again
    uint32_t starved;        // seconds in which the display ran out of pixels in the middle of a picture
    uint32_t longest_stop;   // debug builds: how long the data for the display has stood still, in microseconds
    uint32_t late;           // debug builds: pictures that came too late
    int clock;               // pixel clock that was asked for, in MHz
} display_status_t;

void display_get_status(display_status_t *out);

// Debug commands: right (the picture is right now), watch on|off (repair it when it moves from there),
// repair, bars, slip <microseconds>, shake <times>, clock 48|52, samples, zero (start counting again),
// dark <seconds> (no light until then)
const char *display_command(const char *line);
