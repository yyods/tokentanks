#pragma once
#include <stdint.h>

#include "settings.h"

// The way to the owner's server (PRD 7.10). The panel calls it over SSH from nearly any network, and the reporter there sends its
// messages back through that connection. They are the same as over HTTP, and server_take() answers them.

typedef enum {
    LINK_NONE,                  // the panel has no server
    LINK_CALLING,               // it has not found out anything yet
    LINK_OPEN,                  // the reporter there talks to the panel
    LINK_CUT_OFF,               // nothing comes from the internet here
    LINK_FAR,                   // nobody answers there
    LINK_OTHER,                 // another computer answers there, or the same one with a new key
    LINK_DENIED,                // the server does not let the panel in
    LINK_SILENT,                // it does, but no reporter runs there
} link_state_t;

typedef struct {
    link_state_t state;         // what the last attempt showed
    int64_t since;              // seconds since the start: so long it is open, or not open
    bool inside;                // the panel has reached it in its own network. That does not prove the way from elsewhere
    char public_key[PUBLIC];    // of the panel. Empty: it has none yet
} link_status_t;

void link_start(void);
void link_get_status(link_status_t *out);
const char *link_text(link_state_t state); // for the owner

// A computer with the device key tells the panel which server to call. The panel first asks its owner, on its screen:
// somebody who only knows the key could otherwise lead it to a server of their own. True: it waits for a finger
bool link_offer(const whereabouts_t *there);
bool link_offered(whereabouts_t *out);     // does one wait? Only for ten minutes
void link_decide(const whereabouts_t *there, bool yes); // about the one that the owner has seen. Meanwhile, there can be another

// Debug command: link
const char *link_command(const char *line);
