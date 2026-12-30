#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Updates of the panel through its settings page (PRD M-5). One file has the firmware and the programs for the computers
// (tools/make_update.ps1). It waits in the PSRAM until all of it is there and its signature is right. Until then, nothing in
// the flash changes. Then the keeper writes it into the slot that is not in use, and starts it on trial: after a minute, it has
// to do all that the version before could do. If it does not, or ends in any way, the version before starts again.

typedef struct {                  // the first 512 bytes of the file, little endian
    char mark[8];                 // TokTank1
    char version[32];             // of the firmware, such as 2026-12-28.1530-7b11be9, then zeros
    uint32_t firmware, programs;  // bytes of the two parts that follow. Both are filled up to whole blocks of 4096
    uint8_t sum[32];              // SHA-256 of both together
    uint8_t unused[48];           // zeros
    uint8_t signature[384];       // of the 128 bytes above: RSA with 3072 bits, PSS, SHA-256, a salt of 32 bytes
} update_head_t;

enum { UPDATE_PIECE = 16384 };    // bytes in one message from the page, at most

typedef struct {
    const char *step;             // installing, trying, done (for an hour), or empty
    int percent;                  // of the installing
    char version[32];             // that is being installed
    char problem[240];            // why the last update did not work, in words for the owner, or empty
} update_t;

void update_start(void);          // before anything that can fail. After five crashes in a row, it goes back to the version before
void update_load(void);           // once, after nvs_flash_init() and status_start(): what has become of the last update?
bool update_on_trial(void);       // as long as it is, nothing of the owner's may be saved, erased or formatted, except a Wi-Fi chosen on the panel
void update_keep(void);           // once a second, after everything is saved. It can restart the panel, or work for minutes
int update_slot(void);            // 0 or 1: where this version is

// For the web server. Where the piece goes that begins at this byte of a file with `of` bytes. NULL: it is not the one that the
// panel wants now. *problem says why it cannot take this file at all, in words for the owner
uint8_t *update_place(size_t at, size_t of, size_t size, const char **problem);
const char *update_add(size_t size); // the piece is there. Returns a problem, or NULL
size_t update_wanted(size_t of);     // the byte with which the next piece of a file with so many bytes has to begin

void update_get(update_t *out);
const char *update_news(bool trouble); // for the bar of the home screen, or NULL. The screen asks all the time, so this also shows that it lives

// Debug commands: update (what the bootloader knows), fault crash|hang|later|none (what the next version does wrong), fault <bits>
// (what it cannot do, see update.c)
const char *update_command(const char *line);
