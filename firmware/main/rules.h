#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What a report changes (PRD D-2 to D-5, D-8), what the owner changes (M-7), and what a tank shows (6.2, U-2 to U-7). No
// part of the board is needed here, so tools\test_firmware.ps1 tests all of it on a computer. Times are Unix seconds.
// Percentages are in hundredths: 4550 is 45.5%.

enum { MINUTE = 60, HOUR = 60 * MINUTE, DAY = 24 * HOUR, WEEK = 7 * DAY };
enum { SLACK = 5 * MINUTE }; // D-4: reset times this close are the same
enum { PLACES = 4 };            // on the panel
enum { KNOWN = 8 };             // the panel remembers so many accounts, with those that the owner has removed
enum { NAME_LETTERS = 12 };     // of a name that the owner gives
enum { LONG_OFFLINE = 10 * MINUTE }; // without a network: all tanks are gray (U-7). Without the owner's server: the bar says so
enum { LATE = 21 * MINUTE };    // since the last report: the tank says so (U-6). Two rounds of the reporter, and a minute more for a slow one
enum { TOO_OLD = HOUR };        // since the last report: the tank is gray (U-7)

typedef enum { CLAUDE, OPENAI } provider_t; // in the order of their tanks

typedef struct {
    int used;
    int64_t resets_at;          // 0: this limit is not known
} limit_t;

typedef struct {                // as it arrives (7.3)
    provider_t provider;
    char code[17], plan[25], email[65], computer[33];
    limit_t weekly, five_hour, fable;
    int banked_resets;          // -1: not known
    bool live, test;
} report_t;

typedef struct {
    report_t last;              // the last report, but with the limits that count
    int64_t reported_at;
    bool not_started;           // OpenAI's week starts at the first use. Until then, its reset time moves
    char letter;                // of its name without an address, such as Claude A
    char name[3 * NAME_LETTERS + 1]; // given by the owner, or empty. A Thai letter takes 3 bytes
    int64_t added_at;           // 0: not known
} account_t;

typedef struct {
    int count;                  // on the panel, from left to right
    int known;                  // with the removed ones, which follow in the list
    account_t list[KNOWN];
} accounts_t;

typedef enum {
    TAKEN,
    OLD,                        // from an earlier week, or from one that is over
    MISFIT,                     // these are the numbers of another account
    FULL,                       // there are four accounts already
    LATER,                      // never from the rules: a test with made-up accounts is running (accounts.h)
} result_t;

result_t take_report(accounts_t *all, const report_t *r, int64_t now); // also for a removed account
account_t *find_account(const accounts_t *all, provider_t provider, const char *code); // also a removed one. NULL: not known
bool on_panel(const accounts_t *all, const account_t *a);
bool same_time_of_week(int64_t a, int64_t b);   // do two weeks, perhaps far apart, end at the same time of the week?
bool clear_week(accounts_t *all, const char *code); // false: there is no such account
bool name_account(account_t *a, const char *name);  // empty: its address again. False: too long, or the fonts lack a letter
// Moves an account to a place on the panel, counted from the left with 0, or with PLACES off the panel. That brings a
// removed one back too. False: no place is free
bool place_account(accounts_t *all, const account_t *a, int place);

// The computers that have sent something, the latest first
enum { SEEN = 12 };
typedef struct { char name[33]; int64_t at; } seen_t;
void see_computer(seen_t list[SEEN], const char *name, int64_t now);
void recall_computers(seen_t list[SEEN], const accounts_t *all); // after a restart: who reported last to each account

// How the panel tells times
int64_t midnight(int64_t at); // the beginning of its day
void tell_time(char *out, size_t size, int64_t at, int64_t now); // "today 18:30", "Thu 22:00", or "12 Dec" if that is long gone
void tell_past(char *out, size_t size, int64_t at, int64_t now); // the same, but only "12:30" for today
void tell_age(char *out, size_t size, int64_t minutes);          // "10 min", "3 h", "1 day" or "2 days"
void tell_ago(char *out, size_t size, int64_t at, int64_t now);  // "just now" or "10 min ago"
void tell_date(char *out, size_t size, int64_t at);              // "Sat 2 Jan"

typedef struct {
    char name[65], more[65];    // whose it is, in large letters and in small ones below
    char number[12];            // what is left in percent, or a dash
    enum { TANK_OUTLINE, TANK_BLUE, TANK_AMBER, TANK_RED, TANK_GRAY } look;
    int level;                  // in percent, the same as the number
    int line;                   // time left in hundredths of a percent, or -1: not known
    bool free;                  // the outline has a plus sign (U-12)
    bool reset;                 // the outline is marked "Reset"
    char first[32], second[32]; // the two texts below the tank
    bool small;                 // the second one is as small as the first
} tank_t;

// No account: a free place. now is 0 as long as the panel does not know the time. until: from then on, the login on the owner's
// server that brings this account's numbers can end (U-13), or 0: nothing is known about that.
tank_t tank_of(const account_t *a, int64_t now, bool no_network, int64_t until);
bool login_ends(int64_t until, int64_t now); // is it time to sign in again?
int64_t safe_day(int64_t until);             // the midnight at which the last whole day begins on which the login is sure to live

typedef struct {
    char time[8], date[16];     // such as 12:30 and Sat 26 Dec. Not known: --:-- and nothing
    char news[40];              // how old the newest report is, or why nothing arrives
    bool trouble;               // the news is why all tanks are gray
    bool no_wifi;               // and that is the Wi-Fi's fault
    bool no_server;             // or the panel does not reach the owner's server
    bool begins;                // the panel was off, so old numbers are no trouble yet
    bool cut_off;               // no report could come, so an old number does not say that its login has ended
} bar_t;

// The bar at the top of the home screen (6.1). running: seconds since the start. online: for how many seconds the panel
// has had a network, or below 0: has had none. no_server: for how many seconds it has not reached the owner's server, or 0.
// fault: what only the owner can repair, such as "No Wi-Fi chosen", or NULL.
bar_t bar_of(const accounts_t *all, int64_t now, int64_t running, int64_t online, int64_t no_server, const char *fault);

// The light at night (U-8)
enum { HALVES = 48, LIGHT_STEPS = 10, AS_BEFORE = 255 }; // half hours of a day, and steps of the light. The last one is the light of the day
typedef struct { uint8_t from, until, light; } night_t; // two half hours, counted from midnight, and a step from 1 on
bool night_is_good(const night_t *n);
night_t night_after(night_t before, night_t change); // a part of the change can be AS_BEFORE

// The step of the light now. now is 0 as long as the panel does not know the time. running: seconds since the start. touched:
// when a finger was last there, counted in the same way, or 0. reading: another screen than the home screen is open.
int light_of(const night_t *n, int64_t now, int64_t running, int64_t touched, bool reading);
int fade(int power, int wanted); // what the lamps get 20 ms later, on the way from one power to another

// How far the home screen stands from its place, in pixels (12)
typedef struct { int x, y; } shift_t;
shift_t shift_of(int64_t now);
