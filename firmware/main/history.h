#pragma once
#include <stddef.h>

#include "rules.h"

// How much of its week each account had used at which time, and which computer said so (PRD D-7). The details of an account
// are made from it. This week's readings are in memory. Each week has a file in flash too, until 30 days after its end.
// No part of the board is needed here, so tools\test_firmware.ps1 tests all of it on a computer, also the files.

enum { MOST_READINGS = 1500 };  // a week has 1008 times 10 minutes, and 100 points that can be used
enum { MOST_COMPUTERS = 16 };

typedef struct {
    uint32_t at;                // Unix seconds
    uint16_t used;              // in hundredths of a percent, after merging (D-2)
    uint8_t computer;           // its line in the list of names. 0: nobody knows which computers have used that much
} reading_t;

typedef struct {
    provider_t provider;
    char code[17];
    int64_t resets_at;          // when this week ends
    int count;                  // of the readings. 0: nothing is known
    reading_t list[MOST_READINGS];
    char computers[MOST_COMPUTERS][33];
    int64_t fable_at;           // when a report last had Fable's limit. 0: not since the start
    int saved;                  // so many of the readings are in the file
    int64_t cleared;            // the file of the week that ends then has to go, or 0
} week_t;

typedef struct { week_t weeks[KNOWN]; } history_t; // in no order. Removed accounts keep theirs (M-7)

// After each report that was taken. known_at: when this account was reported before, or 0.
void add_reading(history_t *h, const accounts_t *all, const report_t *r, int64_t known_at);
const week_t *week_of(const history_t *h, const account_t *a); // NULL: there are no readings of its present week
// For the details: a copy of its present week, or an empty one, with the account's present number as the last reading
void copy_week(const history_t *h, const account_t *a, week_t *out);
void clear_readings(history_t *h, const char *code);           // together with clear_week()

// ---- Files. Whoever keeps the accounts locked can let go while flash is written: take a page, write it, mark it. ----
// After any failure, the file system has to be mounted again: what it has in memory can then differ from what is in flash.

typedef struct {
    provider_t provider;
    char code[17], text[1024];
    int64_t resets_at, cleared;
    int from, count;
} page_t;

bool take_page(const week_t *w, page_t *out);                  // what the week's file still lacks. False: nothing
bool write_page(const char *folder, const page_t *page);       // false: it failed. Try again later
void mark_page(history_t *h, const page_t *page);              // it is written
bool load_history(history_t *h, const accounts_t *all, const char *folder); // false: it failed, and some may be missing
int tidy_history(const char *folder, int64_t now);             // removes weeks that ended more than 30 days ago. -1: it failed
