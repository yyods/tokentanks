#pragma once
#include "history.h"
#include "report.h"

// The accounts on the panel, and this week's readings of each. The web server brings reports, the screen reads the result,
// and flash keeps it through a power cut (D-6, D-7). All functions can be called from any task, except those that load or
// save: they wait for flash, so only one task may call them, and none that must be quick.

void accounts_load(void);                    // once, after nvs_flash_init()
void accounts_load_history(void);            // once, before the first report
void accounts_save(void);                    // if something is new
void accounts_save_history(void);            // the same for the readings
void accounts_save_soon(void);               // the next accounts_save() saves the numbers too, which otherwise wait for up to a minute
bool accounts_found(void);                   // flash has accounts and readings, and this version can read them
result_t accounts_report(const report_t *r); // a test report changes nothing
unsigned accounts_get(accounts_t *out);      // the answer changes whenever the accounts do
void accounts_week(const account_t *a, week_t *out); // the copy that details_of() needs
void accounts_computers(seen_t out[SEEN]);   // which have reported since the start, also with a test report
// What the owner changes (6.4): rename, place or clear. NULL: it is done. Otherwise why not, in words for the owner
const char *accounts_change(const change_t *c);
void accounts_logins(const login_t list[LOGINS]); // what the owner's server says about its logins, or NULL: there is no server
int64_t accounts_until(const account_t *a);  // for tank_of()

int64_t panel_time(void);                    // Unix seconds, or 0 until the panel has the time from the internet
bool accounts_sandbox(void);                 // debug: only what tests make up counts at the moment

// Debug commands: accounts (what is known), clear <code> (forget its week, 6.4), sandbox <Unix time> (for tests: it is
// this time now, there are no accounts at first, and nothing is saved. Then only made-up accounts are taken, with a code
// that begins with x), sandbox off (the real time and the real accounts are back, after 10 minutes also by themselves)
const char *accounts_command(const char *line);
