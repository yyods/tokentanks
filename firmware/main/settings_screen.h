#pragma once
#include <stdbool.h>

// The way to the settings page, with its QR code and PIN, and the buttons to all other screens (PRD 6.5).
void settings_screen_open(void); // it closes itself after 5 minutes without a touch. Call with the display locked
bool settings_screen_is_open(void); // and no other one is above it
