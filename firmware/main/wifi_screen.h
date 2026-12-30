#pragma once
#include <stdbool.h>

// Here a person picks a Wi-Fi network and types its password (PRD M-1). Call the first two with the display locked.

void wifi_screen_open(void);    // it closes itself, and then the screen from before is back
bool wifi_screen_private(void); // a person has typed a password, so nothing may be read from the screen

// Debug commands: wifi-screen (open it), typed <text> (is exactly this in the field?)
const char *wifi_screen_command(const char *line);
