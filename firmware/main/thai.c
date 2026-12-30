#include "thai.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { FIRST_MARK = 0x0E30, FREE = 0xE000, RING = 0x0E4D, SARA_AM = 0x0E33 }; // the marks are 0x0E31 to 0x0E4E

static void write(uint8_t *at, uint32_t mark, int moves)
{
    const uint32_t n = (uint32_t)moves | (mark - FIRST_MARK);
    if (!moves) return;
    at[0] = 0xEE;
    at[1] = (uint8_t)(0x80 | n >> 6);
    at[2] = (uint8_t)(0x80 | (n & 0x3F));
}

void thai_shape(char *text)
{
    uint8_t *tone = NULL;   // of the last letter
    uint8_t *tail = NULL;   // the last letter, if it has a lower part that makes room
    uint32_t its_mark = 0;
    int left = 0, raised = 0; // where the next mark above this letter has to go
    for (uint8_t *p = (uint8_t *)text; *p;) {
        if (p[0] != 0xE0 || (p[1] & 0xFE) != 0xB8 || !p[2]) { // no Thai
            tone = tail = NULL, left = raised = 0;
            ++p;
            continue;
        }
        const uint32_t c = 0x0E00 | (uint32_t)(p[1] & 1) << 6 | (p[2] & 0x3F);
        const bool vowel = c == 0x0E31 || (c >= 0x0E34 && c <= 0x0E37) || c == 0x0E47 || c == RING;
        if (vowel) {
            write(p, c, left);
            raised = THAI_RAISED;
        } else if (c >= 0x0E48 && c <= 0x0E4C) {
            write(p, c, left | raised);
            tone = p, its_mark = c;
        } else if (c == SARA_AM) { // it is written after the tone mark, but brings a ring that stands below it
            if (tone) write(tone, its_mark, left | THAI_RAISED);
            tone = NULL, left = raised = 0;
        } else if (c >= 0x0E38 && c <= 0x0E3A) { // it stands below the letter
            if (tail) memcpy(tail, tail[2] == 0x8D ? "\xEE\x82\x80" : "\xEE\x82\x81", 3);
            tail = NULL;
        } else {
            tone = NULL, raised = 0;
            tail = c == 0x0E0D || c == 0x0E10 ? p : NULL;
            left = c == 0x0E1B || c == 0x0E1D || c == 0x0E1F ? THAI_LEFT : 0;
        }
        p += 3;
    }
}

int thai_move(uint32_t *letter)
{
    if (*letter < FREE + THAI_RAISED || *letter >= FREE + 0x80) return 0;
    const int moves = (int)(*letter & (THAI_RAISED | THAI_LEFT));
    *letter = FIRST_MARK + (*letter & 0x1F);
    return moves;
}
