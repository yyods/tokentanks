#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

// Which finger LVGL gets to see. It follows only one, and its keys lose both letters when the second finger lands
// before the first has left, or when a finger rolls a little and crosses the edge of a key. Both are normal in fast
// typing. So the newest finger counts and the one before it is lifted first, and a finger that rests does not move.

typedef struct { int id, x, y; } finger_t; // id: 0 to 31

typedef struct {
    finger_t landed, last;  // the finger that counts: where it landed, and where it is
    int looks;              // since it landed
    bool down, sliding;
    uint32_t old;           // fingers that are still on the glass but do not count any more, one bit each
} follow_t;

enum {
    FOLLOW_REST = 20,       // px: less is not a movement
    FOLLOW_JUMP = 60,       // px between two looks: too fast for one finger,
    FOLLOW_TAP = 3,         // unless it has just landed. A tap takes at least three looks, and a fast swipe starts at once
};

static inline int follow_distance(finger_t a, finger_t b)
{
    const int dx = abs(a.x - b.x), dy = abs(a.y - b.y);
    return dx > dy ? dx : dy;
}

// Takes all fingers on the glass, about a hundred times a second. Returns false when LVGL should see none.
static inline bool follow(follow_t *f, const finger_t *now, int count, finger_t *out)
{
    const finger_t *same = NULL, *newest = NULL;
    uint32_t here = 0;
    for (int i = 0; i < count; ++i) {
        const uint32_t bit = 1u << (now[i].id & 31);
        here |= bit;
        if (f->down && now[i].id == f->last.id) same = &now[i];
        else if (!(f->old & bit)) newest = &now[i];
    }
    f->old &= here;
    if (!f->down) {
        if (!newest) return false;
        *f = (follow_t){.landed = *newest, .last = *newest, .down = true, .old = f->old};
        *out = *newest;
        return true;
    }
    // The chip gives the number of a finger that has left to the next one that lands.
    const bool jumped = same && ++f->looks >= FOLLOW_TAP && !f->sliding && follow_distance(*same, f->last) > FOLLOW_JUMP;
    if (!same || jumped || newest) {
        if (same && !jumped) f->old |= 1u << (f->last.id & 31);
        f->down = false;
        return false; // LVGL must see this finger lifted before the next one lands
    }
    f->last = *same;
    if (follow_distance(f->last, f->landed) > FOLLOW_REST) f->sliding = true;
    *out = f->sliding ? f->last : f->landed;
    return true;
}
