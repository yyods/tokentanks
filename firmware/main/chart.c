#include "chart.h"

#include <assert.h>
#include <math.h>

#include "esp_heap_caps.h"
#include "ui.h"

enum { EDGE = 12, W = CHART_W + 2 * EDGE, H = CHART_H + 2 * EDGE }; // half of the big dot can lie outside
enum { AXIS = UI_PRESSED, TIME_LEFT = 0xB8BCB8 };                   // the design's #F2F2F2 at 75%, mixed before

static uint16_t (*picture)[W];
static uint8_t (*cover)[W];     // how much of each pixel is covered by what is marked and not painted yet, up to 255
static int first = H, last = -1; // the rows that have marks

// Marks a line with round ends. Where lines overlap, the highest value counts, so joints do not show.
static void mark(float ax, float ay, float bx, float by, float width)
{
    const float r = width / 2 + 0.5f, dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
    const int top = LV_MAX((int)(LV_MIN(ay, by) - r), 0), bottom = LV_MIN((int)(LV_MAX(ay, by) + r), H - 1);
    const float slope = dy ? dx / dy : 0, half = dy ? r * sqrtf(length2) / fabsf(dy) : W;
    for (int y = top; y <= bottom; ++y) {
        const float middle = ax + (y - ay) * slope, py = y - ay; // only the pixels of this row that are near the line
        const int from = LV_MAX((int)LV_MAX(LV_MIN(ax, bx) - r, middle - half), 0);
        const int to = LV_MIN((int)LV_MIN(LV_MAX(ax, bx) + r, middle + half), W - 1);
        for (int x = from; x <= to; ++x) {
            const float px = x - ax, along = px * dx + py * dy;
            const float t = along <= 0 ? 0 : along >= length2 ? 1 : along / length2;
            const float ex = px - t * dx, ey = py - t * dy, distance2 = ex * ex + ey * ey;
            if (distance2 >= r * r) continue;
            const int c = distance2 <= (r - 1) * (r - 1) ? 255 : (int)((r - sqrtf(distance2)) * 255);
            if (c > cover[y][x]) cover[y][x] = c;
        }
    }
    first = LV_MIN(first, top);
    last = LV_MAX(last, bottom);
}

static void paint(uint32_t color) // all that is marked
{
    const uint16_t c = lv_color_to_u16(lv_color_hex(color));
    for (int y = first; y <= last; ++y)
        for (int x = 0; x < W; ++x)
            if (cover[y][x]) {
                picture[y][x] = lv_color_16_16_mix(c, picture[y][x], cover[y][x]);
                cover[y][x] = 0;
            }
    first = H, last = -1;
}

static void fill_below(const spot_t *level, int spots, uint32_t color) // its hard edge lies under the level's line
{
    static int16_t from[CHART_W];
    const uint16_t c = lv_color_to_u16(lv_color_hex(color));
    for (int x = 0; x < CHART_W; ++x) from[x] = CHART_H;
    for (int i = 0; i + 1 < spots; ++i) {
        const spot_t a = level[i], b = level[i + 1];
        for (int x = LV_MAX(a.x, 0); x < b.x && x < CHART_W; ++x) from[x] = a.y + (x - a.x) * (b.y - a.y) / (b.x - a.x);
    }
    for (int y = 0; y < CHART_H; ++y)
        for (int x = 0; x < CHART_W; ++x)
            if (y >= from[x]) picture[EDGE + y][EDGE + x] = c;
}

static void fill(int x, int y, int width, int height, uint32_t color)
{
    const uint16_t c = lv_color_to_u16(lv_color_hex(color));
    for (const int end = y + height; y < end; ++y)
        for (int i = 0; i < width; ++i) picture[y][x + i] = c;
}

static void draw_dot(float x, float y, float width, uint32_t color)
{
    mark(x, y, x, y, width);
    paint(color);
}

void chart_draw(lv_obj_t *chart, const details_t *d, bool blank, uint32_t line, uint32_t area)
{
    const spot_t *const level = d->level;
    const int across = d->dot.x - level[0].x, down = d->dot.y - level[0].y;
    const bool has_line = d->spots && across * across + down * down >= 20 * 20; // what a shorter one shows beside the dot looks like dirt
    fill(0, 0, W, H, UI_CARD);
    if (has_line && across > 8) fill_below(level, d->spots, area); // a narrower area looks like a line
    if (blank) { // dashed, like a tank without a number. The axis closes it below
        const int from = EDGE + d->blank.from, width = d->blank.to - d->blank.from, dashes = (width - 1) / 10;
        for (int i = 0; i <= dashes; ++i) fill(from + i * (width - 6) / dashes, EDGE, 6, 2, AXIS);
        for (int y = 0; y < CHART_H - 6; y += 10) fill(from, EDGE + y, 2, 6, AXIS), fill(from + width - 2, EDGE + y, 2, 6, AXIS);
    }
    fill(EDGE, EDGE + CHART_H - 1, CHART_W, 2, AXIS);
    mark(EDGE, EDGE, EDGE + CHART_W, EDGE + CHART_H, 3);
    paint(TIME_LEFT);
    if (has_line)
        for (int i = 0; i + 1 < d->spots; ++i) mark(EDGE + level[i].x, EDGE + level[i].y, EDGE + level[i + 1].x, EDGE + level[i + 1].y, 5);
    paint(line);

    const float x = EDGE + d->dot.x, y = EDGE + d->dot.y;
    if (d->end.x) { // what is expected ends in a ring, and what was reported in a dot
        const float ex = EDGE + d->end.x, ey = EDGE + d->end.y, dx = x - ex, dy = y - ey, length = sqrtf(dx * dx + dy * dy);
        for (float s = 16; s <= length - 17; s += 13) mark(ex + (s - 1.5f) / length * dx, ey + (s - 1.5f) / length * dy, ex + (s + 1.5f) / length * dx, ey + (s + 1.5f) / length * dy, 4);
        paint(line);
        draw_dot(ex, ey, 20, UI_CARD);
        draw_dot(ex, ey, 14, line);
        draw_dot(ex, ey, 8, UI_CARD);
    }
    if (d->dot.x) draw_dot(x, y, 24, UI_CARD), draw_dot(x, y, 16, line);
    lv_obj_invalidate(chart);
}

lv_obj_t *chart_create(lv_obj_t *parent, int x, int y)
{
    if (!picture) { // 400 kB. They stay for the next time
        picture = heap_caps_calloc(H, sizeof(*picture), MALLOC_CAP_SPIRAM);
        cover = heap_caps_calloc(H, sizeof(*cover), MALLOC_CAP_SPIRAM);
        assert(picture && cover);
    }
    lv_obj_t *chart = lv_canvas_create(parent);
    lv_canvas_set_buffer(chart, picture, W, H, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(chart, x - EDGE, y - EDGE);
    return chart;
}
