#pragma once
#include "settings.h"

// Reads a report (PRD 7.3). False: it is malformed, or a number is out of range. Fields that this version does not know
// are ignored, so that a newer reporter can talk to an older panel. text ends with a zero byte.
bool read_report(const char *text, int64_t now, report_t *out);
bool read_riddle(const char *text, char out[65]);            // the same for what only somebody can answer who has the device key
bool read_whereabouts(const char *text, whereabouts_t *out); // and for where the owner's server is. Without a host: it only asks

enum { LOGINS = 8 };
typedef struct { char code[17]; int64_t until; } login_t; // to a Claude account. It can end from then on, in Unix seconds (U-13)
typedef struct {                // what a computer says once a minute (7.6)
    char computer[33];
    login_t logins[LOGINS];     // those of the owner's server. The first one without a code ends the list
} hello_t;
bool read_hello(const char *text, hello_t *out);

typedef struct {
    enum { RENAME, PLACE, CLEAR, ZONE, NIGHT, NEW_KEY, NO_SERVER } what;
    provider_t provider;        // these two: of the account
    char code[17];
    int place;                  // from the left, or PLACES: off the panel
    char name[65];              // the account's new name, or that of the time zone, such as Asia/Bangkok
    char rule[65];              // of the time zone, in the form that the C library knows, such as <+07>-7
    night_t night;              // what is missing in the message is AS_BEFORE
} change_t;

bool read_change(const char *text, change_t *out);     // the same for what the settings page wants (6.4)
