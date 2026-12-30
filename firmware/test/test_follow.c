// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <stdio.h>
#include "../main/follow.h"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

// Stands in for LVGL's keys, 90 px wide: a key counts when the finger is lifted on the key where it landed.
static follow_t f;
static int key = -1, start = -1;
static char typed[4096];
static int length;

static void look(int count, const finger_t *now)
{
    finger_t p;
    if (follow(&f, now, count, &p)) {
        if (start < 0) start = key = p.x / 90;
        else if (p.x / 90 != start) key = -1; // like LVGL: a key that the finger leaves does not count
    } else if (start >= 0) {
        if (key >= 0) typed[length++] = (char)('a' + key);
        start = key = -1;
    }
    typed[length] = '\0';
}

#define LOOK(...) do { const finger_t now[] = {__VA_ARGS__}; look(sizeof(now) / sizeof(now[0]), now); } while (0)
static void nothing(void) { look(0, NULL); }
static void begin(void) { nothing(); nothing(); length = 0; typed[0] = '\0'; f = (follow_t){0}; }

static int same(const char *expected)
{
    int i = 0;
    while (expected[i] && expected[i] == typed[i]) ++i;
    if (expected[i] == typed[i]) return 1;
    printf("typed \"%s\" instead of \"%s\"\n", typed, expected);
    return 0;
}

enum { A = 45, B = 135, C = 225, D = 315 }; // the middle of four keys

int main(void)
{
    begin(); // one after the other
    LOOK({0, A, 9}); LOOK({0, A, 9}); nothing(); LOOK({0, B, 9}); nothing();
    CHECK(same("ab"));

    begin(); // the second lands before the first has left
    LOOK({0, A, 9}); LOOK({0, A, 9}, {1, B, 9}); LOOK({0, A, 9}, {1, B, 9}); LOOK({1, B, 9}); nothing();
    CHECK(same("ab"));

    begin(); // the first stays on the glass all the time
    LOOK({0, A, 9}); LOOK({0, A, 9}, {1, B, 9}); LOOK({0, A, 9}, {1, B, 9}); LOOK({0, A, 9}); LOOK({0, A, 9}, {1, C, 9});
    LOOK({0, A, 9}, {1, C, 9}); LOOK({0, A, 9}); nothing(); LOOK({0, D, 9}); nothing();
    CHECK(same("abcd"));

    begin(); // one leaves and another lands between two looks, on the next key, with the same number
    for (int x = A; x <= C; x += B - A) for (int i = 0; i < 4; ++i) LOOK({0, x, 9});
    nothing();
    CHECK(same("abc"));

    begin(); // a finger that lands near an edge and rolls over it
    LOOK({0, 85, 9}); LOOK({0, 92, 9}); LOOK({0, 97, 9}); LOOK({0, 91, 9}); nothing();
    CHECK(same("a"));

    begin(); // a real slide is no key, and stays one movement however fast it is
    LOOK({0, A, 9}); LOOK({0, A + 30, 9}); LOOK({0, A + 130, 9}); LOOK({0, A + 260, 9}); nothing();
    CHECK(same(""));

    begin(); // also when it is fast from the start
    LOOK({0, A, 9}); LOOK({0, A + 110, 9}); LOOK({0, A + 260, 9}); LOOK({0, A + 420, 9}); nothing();
    CHECK(same(""));

    begin(); // five fingers at once: nothing breaks, and the next tap counts
    LOOK({0, A, 9}, {1, B, 9}, {2, C, 9}, {3, D, 9}, {4, D, 99}); nothing(); length = 0; LOOK({0, A, 9}); nothing();
    CHECK(same("a"));

    // Fast typing with two fingers: every key, in the right order, whatever the overlap
    unsigned seed = 1;
    for (int round = 0; round < 20000; ++round) {
        begin();
        char expected[41];
        int previous = -1, id = 0;
        for (int i = 0; i < 40; ++i) {
            seed = seed * 1103515245u + 12345u;
            const unsigned r = seed >> 8;
            const int k = (int)(r % 11), overlap = (int)(r / 11 % 4), hold = 2 + (int)(r / 44 % 5);
            expected[i] = (char)('a' + k);
            const int before = previous * 90 + 45, here = k * 90 + 20 + (int)(r / 220 % 50);
            if (previous >= 0) {
                for (int j = 0; j < overlap; ++j) LOOK({id, before, 9}, {!id, here, 9});
                if (!overlap) nothing();
                id = !id;
            }
            for (int j = 0; j < hold; ++j) LOOK({id, here + j * 3, 9 + j}); // rolls up to 18 px
            previous = k;
        }
        expected[40] = '\0';
        nothing();
        if (!same(expected)) { ++failures; break; }
    }
    printf(failures ? "%d FAILED\n" : "fingers: all right\n", failures);
    return failures != 0;
}
