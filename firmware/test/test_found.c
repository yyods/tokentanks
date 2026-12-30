// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <stdio.h>
#include <stdlib.h>
#include "../main/found.h"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

int main(void)
{
    network_found_t list[NETWORK_MOST] = {0};
    int n = 0;
    n = add_found(list, n, "home", -60, NETWORK_PASSWORD);
    n = add_found(list, n, "", -20, NETWORK_OPEN); // hidden
    n = add_found(list, n, "cafe", -50, NETWORK_OPEN);
    n = add_found(list, n, "office", -70, NETWORK_USER_NAME);
    CHECK(n == 3 && !strcmp(list[0].ssid, "cafe") && !strcmp(list[1].ssid, "home") && !strcmp(list[2].ssid, "office"));
    n = add_found(list, n, "office", -80, NETWORK_OPEN); // weaker: nothing changes
    CHECK(n == 3 && list[2].signal == -70 && list[2].kind == NETWORK_USER_NAME);
    n = add_found(list, n, "office", -40, NETWORK_PASSWORD); // stronger: moves up
    CHECK(n == 3 && !strcmp(list[0].ssid, "office") && !strcmp(list[1].ssid, "cafe") && !strcmp(list[2].ssid, "home"));
    CHECK(list[0].signal == -40 && list[0].kind == NETWORK_PASSWORD);
    n = add_found(list, n, "12345678901234567890123456789012", -90, NETWORK_OPEN); // the longest name
    CHECK(n == 4 && strlen(list[3].ssid) == 32);

    // Whatever comes in: sorted, no name twice, and the strongest are never lost
    srand(1);
    for (int round = 0; round < 20000; ++round) {
        int best[60], given = rand() % 80, names = 1 + rand() % 60;
        for (int i = 0; i < 60; ++i) best[i] = -999;
        memset(list, 0, sizeof(list));
        n = 0;
        for (int i = 0; i < given; ++i) {
            const int who = rand() % names, signal = -30 - rand() % 65;
            char name[8];
            snprintf(name, sizeof(name), "n%d", who);
            n = add_found(list, n, name, signal, NETWORK_OPEN);
            if (signal > best[who]) best[who] = signal;
        }
        int different = 0, stronger = 0;
        for (int i = 0; i < 60; ++i) different += best[i] > -999;
        CHECK(n == (different < NETWORK_MOST ? different : NETWORK_MOST));
        for (int i = 0; i < n; ++i) {
            if (i) CHECK(list[i - 1].signal >= list[i].signal);
            CHECK(list[i].signal == best[atoi(list[i].ssid + 1)]);
            for (int j = 0; j < i; ++j) CHECK(strcmp(list[i].ssid, list[j].ssid));
        }
        for (int i = 0; i < 60 && n; ++i) stronger += best[i] > list[n - 1].signal;
        CHECK(stronger < NETWORK_MOST);
        if (failures) break;
    }
    printf(failures ? "%d FAILED\n" : "networks found: all right\n", failures);
    return failures != 0;
}
