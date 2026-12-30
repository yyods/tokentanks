#pragma once
#include <string.h>

// The networks that a search has found, one entry for each name.

typedef enum {
    NETWORK_PASSWORD, NETWORK_OPEN,
    NETWORK_USER_NAME, NETWORK_UNSUPPORTED, // the panel cannot join these
} network_kind_t;

typedef struct {
    char ssid[33];
    int signal; // dBm
    network_kind_t kind;
} network_found_t;

enum { NETWORK_MOST = 30 };

// Puts a network into the list, strongest first. Returns the new number of entries.
static inline int add_found(network_found_t *list, int count, const char *ssid, int signal, network_kind_t kind)
{
    if (!ssid[0]) return count; // hidden
    int at = 0;
    while (at < count && strcmp(list[at].ssid, ssid)) ++at;
    if (at < count && signal <= list[at].signal) return count; // the same network, from an access point farther away
    if (at == count) {
        if (count < NETWORK_MOST) ++count;
        else if (signal <= list[--at].signal) return count; // full
    }
    for (; at > 0 && list[at - 1].signal < signal; --at) list[at] = list[at - 1];
    list[at] = (network_found_t){.signal = signal, .kind = kind};
    strncpy(list[at].ssid, ssid, sizeof(list[at].ssid) - 1);
    return count;
}
