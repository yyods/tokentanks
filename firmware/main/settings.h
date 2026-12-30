#pragma once
#include "line.h"
#include "rules.h"

// What the settings page can change, apart from the accounts, and the secrets of this panel (PRD M-2 to M-4, 7.10). All
// functions can be called from any task, except the first two: they wait for flash.

typedef struct {                // the owner's server, which the panel calls (link.h)
    char host[129], user[33];   // its name on the internet or its address, and for whom the reporter runs there. Empty: there is none
    char local[16];             // its address in its own network, or empty
    char key[PUBLIC];           // its public key, so that the panel knows it again
    uint16_t port, local_port;
} whereabouts_t;

typedef struct {
    char pin[7];                // for the settings page
    char key[65];               // for the computers: with it they may send reports
    char zone[65], rule[65];    // the time zone, such as Asia/Bangkok, and what the C library needs of it, such as <+07>-7
    night_t night;              // when the panel gets dim, and how much light it has then
    whereabouts_t server;
} settings_t;

void settings_load(void);       // once, after nvs_flash_init(). At the very first start, it makes a PIN and a key, still unsaved
void settings_save(void);       // if something is new
void settings_get(settings_t *out);
bool settings_found(void);      // flash has the PIN and the key, and this version can read them
void settings_new_key(void);    // from now on, only computers that have the new one can send
void settings_set_zone(const char *zone, const char *rule);
void settings_set_night(night_t change); // see night_after()
void settings_set_server(const whereabouts_t *there);
bool settings_secret(char out[SECRET]); // the panel's own private key, for its server. False: there is none yet
void settings_set_secret(const char *secret);
void settings_sandbox(bool on); // debug: the PIN is 123456, the zone Bangkok, the night is as at first, there is no server and no private key, and what changes is neither saved nor kept

// The chip's usual random numbers are too weak for keys, because its radio is in the other chip. Between these two calls,
// they are strong. Only one task at a time can be in between, the others wait.
void strong_random_begin(void);
void strong_random_end(void);

// Debug commands: key <the device key>, pin
const char *settings_command(const char *line);
