#pragma once
#include "history.h"

// What the details of an account show (PRD 6.3, 6.6): all texts, and the points of the chart. As with rules.h, no part of
// the board is needed here, so tools\test_firmware.ps1 tests all of it on a computer.

enum { CHART_W = 672, CHART_H = 168 };          // pixels for 7 days, and for 0 to 100%
enum { MOST_SPOTS = 2 * CHART_W + 8, MOST_PARTS = 8, MOST_FACTS = 6 };

typedef struct { int16_t x, y; } spot_t;        // from the corner where the week starts with 100%

typedef struct {
    tank_t tank;                                // as on the home screen
    char title[65], plan[96];                   // whose it is, and what follows in small letters
    char headline[48], explanation[64];

    bool chart;
    int spots;                                  // of the level's line. 0: there is no week to draw
    spot_t level[MOST_SPOTS];
    spot_t dot;                                 // where the line ends: now, or at the last report if the number cannot be trusted
    spot_t end;                                 // where the forecast ends. x is 0: there is none
    char end_text[16];                          // the words beside that place
    struct { int16_t from, to; char text[40]; } blank; // where the panel knows nothing, and two lines about it. to is 0: no such place
    struct { char name[16]; int16_t x; bool today; } days[8]; // what stands below, by its middle

    char used[32];                              // the title of the parts
    bool by_day;                                // there is one for each day of the week
    int together;                               // of so many first days, only the sum is known. It is in the first one
    struct { char name[40]; int percent; bool today, unknown; } parts[MOST_PARTS]; // percent -1: nothing is known of that day
    char login[28];                             // what is known about the one on the owner's server, if it is time to sign in again (U-13).
                                                // It takes the place of the parts, and used is its title
    struct { char name[20], value[28]; } facts[MOST_FACTS];
} details_t;

// w: from copy_week(), and changed here. bar: what the home screen's bar says, and no_network: for so long that all tanks
// are gray. until: as for tank_of().
void details_of(details_t *out, const account_t *a, week_t *w, int64_t now, const bar_t *bar, bool no_network, int64_t until);

// Where the labels in the chart stand free of all lines and of each other: the left end of their (first) baseline. If there
// is no such place, y is NOWHERE. Only the screen knows how wide they are.
enum { NOWHERE = -100 };
typedef enum { LABEL_BLANK, LABEL_END, LABEL_TIME, LABELS } label_t; // blank.text, end_text and "time left"
void place_labels(const details_t *d, const int *widths, spot_t *places);
