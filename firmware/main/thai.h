#pragma once
#include <stdint.h>

// LVGL puts every letter at its usual place. But some Thai marks have to move: a tone mark stands above the vowel that is
// there already, and all marks make room for the stem of a tall letter. thai_shape() writes into a text which of them move
// and how, with letters that Unicode leaves free for such use. The fonts turn them back with thai_move(). And before a vowel
// that stands below them, ญ and ฐ lose their lower part: the fonts have those two as U+E080 and U+E081 (make_fonts.py).
enum { THAI_RAISED = 0x20, THAI_LEFT = 0x40 };

void thai_shape(char *text);        // UTF-8. Its length stays the same
int thai_move(uint32_t *letter);    // gives the usual letter back, and how it moves. 0: not at all
