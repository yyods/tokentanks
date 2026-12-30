// Tests which Thai marks move (firmware/main/thai.c). Whether they then look right, only a picture of the panel shows.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../main/thai.c"

static int failed;

// The text as it is told to the fonts: + in front of a mark that is raised, < in front of one that moves to the left
static void check(const char *text, const char *expected)
{
    char shaped[64], seen[160] = "";
    snprintf(shaped, sizeof(shaped), "%s", text);
    thai_shape(shaped);
    if (strlen(shaped) != strlen(text)) printf("'%s' has another length now\n", text), ++failed;
    for (const unsigned char *p = (const unsigned char *)shaped; *p;) {
        if (p[0] < 0xE0 || !p[1] || !p[2]) {
            strncat(seen, (const char *)p++, 1);
            continue;
        }
        uint32_t c = (uint32_t)(p[0] & 15) << 12 | (uint32_t)(p[1] & 63) << 6 | (p[2] & 63);
        const int moves = thai_move(&c);
        const char letter[] = {(char)(0xE0 | c >> 12), (char)(0x80 | (c >> 6 & 63)), (char)(0x80 | (c & 63)), 0};
        if (moves & THAI_RAISED) strcat(seen, "+");
        if (moves & THAI_LEFT) strcat(seen, "<");
        strcat(seen, letter);
        p += 3;
    }
    if (strcmp(seen, expected)) printf("'%s' became '%s' instead of '%s'\n", text, seen, expected), ++failed;
}

int main(void)
{
    check("", "");
    check("Studio 2 – é", "Studio 2 – é");
    check("บ้านสวน", "บ้านสวน");                 // a tone mark alone stays
    check("ที่ทำงาน", "ที+่ทำงาน");                // above a vowel
    check("น้ำผึ้ง", "น+้ำผึ+้ง");                  // the ring of SARA AM comes after the tone mark
    check("ป้า", "ป<้า");                        // a tall letter
    check("ปี่ ฝั่ง ฟื้น", "ป<ี+<่ ฝ<ั+<่ง ฟ<ื+<้น"); // both
    check("ปู่", "ปู<่");                          // a vowel below changes nothing above
    check("ป้ำ", "ป+<้ำ");
    check("ก็ เป็น", "ก็ เป<็น");
    check("ศิลป์ สิทธิ์", "ศิลป<์ สิทธิ+์");
    check("กตัญญู", "กตัญ\uE080ู");                // the vowel takes the place of the letter's lower part
    check("ญาณ ฐาน ญี่", "ญาณ ฐาน ญี+่");       // without a vowel below, it stays
    check("รัฐบุรุษ ฐู", "รัฐบุรุษ \uE081ู");
    check("ป", "ป");
    check("ี่", "ี+่");                            // makes no sense, and does no harm
    check("ท\xE0\xB8", "ท\xE0\xB8");             // a letter that was cut off
    check("ที\xE0", "ที\xE0");

    srand(1);
    for (int i = 0; i < 300000; ++i) { // anything at all: the length stays, and shaping it again changes nothing
        char text[24], once[24];
        const int length = rand() % 23;
        for (int j = 0; j < length; ++j) text[j] = (char)(rand() % 3 ? (const int[]){0xE0, 0xB8, 0xB9, 0xB4, 0x88, 0x9B, 0xB3, 0xEE}[rand() % 8] : 1 + rand() % 255);
        text[length] = '\0';
        strcpy(once, text);
        thai_shape(once);
        if ((int)strlen(once) != length) ++failed;
        strcpy(text, once);
        thai_shape(text);
        if (strcmp(text, once)) ++failed;
    }
    printf("Thai: %s\n", failed ? "FAILED" : "all right");
    return failed != 0;
}
