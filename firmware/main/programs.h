#pragma once
#include "esp_partition.h"

// The reporters for the computers. The panel hands them out itself, so that a computer needs neither the internet nor a
// login to get one (PRD 7.2). tools\build_reporter.ps1 packs them into one file. Each of the two versions of the firmware
// that the flash can hold has a partition for the programs that came with it (update.h).

void programs_start(void);       // again and again while the panel is online. Answers at port 81: / is the list, /linux-amd64 a program
unsigned programs_stack(void);   // as server_stack(). 0: it has handed out nothing yet
const esp_partition_t *programs_place(int slot); // of the version in this slot, 0 or 1. NULL: there is none
const char *programs_list(void); // JSON with the version and, for each system, its size and checksum. NULL: there are none
