#pragma once
#include "details.h"
#include "lvgl.h"

// The chart of the account details (PRD 6.6). It is a picture in PSRAM that is drawn once when something changes. LVGL
// only copies it, so a redraw costs the same with 2 or with 1,300 spots, and what LVGL's lines cannot do does not matter:
// smooth joints, dots along a sloping line, and places between two pixels.

lv_obj_t *chart_create(lv_obj_t *parent, int x, int y); // where the week starts with 100%
// Call it with the display locked, never while LVGL draws. blank: show the part of which nothing is known
void chart_draw(lv_obj_t *chart, const details_t *d, bool blank, uint32_t line, uint32_t area);
