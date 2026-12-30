#pragma once
#include <stdbool.h>
#include <stddef.h>

// The lamps behind the picture (PRD U-8, "The light" in docs/development/BOARD.md). Nothing else sets them. How bright they have
// to be is decided 50 times a second by light_of() in rules.c, so nobody has to remember what it was before.
void light_start(void);                  // when the home screen is there. Call with the display locked
void light_show(int step, int seconds);  // this step for so long, whatever the hour. 0 is dark. From any task
void light_pause(bool on);               // while there is no picture. It is dark when this returns
void light_tell(char *out, size_t size); // such as "step 6 of 10, power 142 of 1023"
