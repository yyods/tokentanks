#pragma once
#include "link.h"
#include "rules.h"
#include "settings.h"
#include "update.h"

// What the settings page shows (page.html, PRD 6.4), as JSON, and who may see it. No part of the board is needed here, so
// tools\test_firmware.ps1 tests it on a computer.

typedef struct {
    const accounts_t *accounts;
    const seen_t *computers;    // SEEN of them
    const settings_t *settings;
    const char *address;        // of the panel in its network
    const char *software;       // the panel's version
    const char *programs;       // the list of the reporters that it hands out, as JSON, or NULL
    const update_t *update;
    link_state_t link;          // to the owner's server
    const char *link_text;      // the same in words
    int64_t now;                // 0: the time is not known yet
} page_state_t;

char *page_state(const page_state_t *s); // free() it. NULL: no memory

// Somebody in the network could try all PINs. After five wrong ones in a row from one device, the panel looks at only one a
// minute from there. Nobody else has to wait for that.
typedef struct { int wrong; int64_t at; } tries_t; // of one device
bool may_try(const tries_t *t, int64_t milliseconds);
void count_try(tries_t *t, bool right, int64_t milliseconds);
