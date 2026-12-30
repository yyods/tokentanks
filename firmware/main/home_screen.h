#pragma once
#include "rules.h"

// The four tanks (PRD 6.1, 6.2, 6.6). It is always there, below all other screens. A tap on a tank opens its details (U-9).
// One on a free place opens the settings, whose page says how to add an account (U-12), and so does a finger that rests anywhere for
// three seconds (6.5).
void home_screen_show(void); // call with the display locked
bool home_screen_is_open(void); // nothing is above it. The same

// For the details of an account: what the bar says, and true if the panel has had no network for so long that all tanks are
// gray (U-7). Call with the display locked
bool home_screen_offline(const bar_t **says);
