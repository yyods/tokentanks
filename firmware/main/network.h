#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "found.h"

// Wi-Fi through the ESP32-C6, and internet time.

typedef struct {
    bool ready;           // the radio is on and answers
    bool off;             // it stays silent until the power is switched off and on
    bool online;          // has an address, and the router has not gone silent
    bool heard;           // the router has answered since then
    char ssid[33];        // the saved network, or empty
    char address[16];
    char name[64];        // the panel is at http://<name>.local, too
    int signal;           // dBm
    char text[96];        // for the screen, never contains the password
} network_status_t;

void network_start(void);
void network_get_status(network_status_t *out);
int network_signal_level(int signal); // 1 weak, 2 good, 3 strong
const char *network_signal_text(int signal);
int64_t network_time(void); // Unix seconds, or 0 until it has come from the internet
void network_offer_time(int64_t now); // the owner's server knows it, too (link.c). It counts until the internet's has come
bool network_reaches(const char *address); // is this address in the network where the panel is?
// What a call to the server has shown (link.c): does anything come from the internet? Not even a name, only a name, or a whole
// connection. The last one also counts for each message that comes over an open line
typedef enum { TRAFFIC_NONE, TRAFFIC_LITTLE, TRAFFIC_GOOD } traffic_t;
void network_traffic(traffic_t seen);
void network_count_anew(void); // the starts so far were no sign of a faulty Wi-Fi chip
__attribute__((noreturn)) void network_restart_panel(void); // on purpose, so it is no such sign either

// While somebody is choosing a network, the panel does not look for the saved one, because that stops a search.
void network_choosing(bool on);
void network_search(void);
int network_get_found(network_found_t out[NETWORK_MOST]); // strongest first, or -1 while the search is running

typedef enum {
    JOIN_NONE, JOIN_RUNNING, JOIN_DONE, JOIN_NOT_SAVED,
    JOIN_WRONG_PASSWORD, JOIN_NEEDS_PASSWORD, JOIN_NEEDS_NONE, JOIN_NOT_FOUND, JOIN_UNSUPPORTED, JOIN_FULL, JOIN_NO_ADDRESS, JOIN_FAILED, JOIN_NO_WIFI,
} network_join_t;

bool network_valid(const char *ssid, const char *password); // do they have a possible length?
// Tries a network. It is saved when the router has given the panel an address. Otherwise the saved one stays.
esp_err_t network_join(const char *ssid, const char *password);
bool network_cancel_join(void); // false: too late, because the network works and is being saved
network_join_t network_get_join(void);
const char *network_join_text(network_join_t result);

// Debug commands: scan, drop, forget (the saved network), deaf on|off (ignore most of the router's answers, to test the
// repair of a dead connection), mute (start again with a silent Wi-Fi chip, until the next reset over USB or power
// cut), mute once (the chip only misses this one start), mute later (it misses the next three, whenever they come), fake networks, fake <reason> (attempts to join fail like this, without the radio; 0: they work, but nothing
// is saved), fake wait (they do not end), fake away (the radio looks for a name that is not there, as if the router were
// off), fake off (they are real again; only a restart brings the saved network back if fake <reason> has replaced it)
const char *network_command(const char *line);
