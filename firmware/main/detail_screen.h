#pragma once
#include "rules.h"

// The details of one account beside a strip with all four (PRD U-9, 6.3). It closes itself after a minute without a touch.
void detail_screen_open(const account_t *a); // call with the display locked
