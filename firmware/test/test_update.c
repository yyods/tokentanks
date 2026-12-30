// Runs on the computer, not on the board: tools\test_firmware.ps1
// An update from its first piece to the second start of the new version. This is the real code with ESP-IDF's own mbedtls and a
// file that make_update.py has signed. Flash and bootloader are made up. They follow bootloader_utility.c and esp_ota_ops.c, and
// the power can go at every erase and at every write.
#include "mbedtls_whole.h" // first, because it chooses the parts
#include <setjmp.h>
#include "stub/board.h"

static int64_t running;         // microseconds since the start
#undef vTaskDelay
#define vTaskDelay(ticks) (running += (ticks) * 1000LL)
static bool no_memory;
#undef heap_caps_malloc
#define heap_caps_malloc(size, where) (no_memory ? NULL : malloc(size))
static size_t strlcpy(char *to, const char *from, size_t size) { return (size_t)snprintf(to, size, "%s", from); }
#include "../main/update.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { if (++failures < 10) printf("line %d: %s\n", __LINE__, #condition); } } while (0)

// The public key and an update that make_update.py example has signed. The private key was thrown away
asm(".data\n.globl _binary_update_key_der_start\n_binary_update_key_der_start: .incbin \"update_example.der\"\n"
    ".globl _binary_update_key_der_end\n_binary_update_key_der_end: .byte 0\n"
    ".balign 4\n.globl example\nexample: .incbin \"update_example.tokentanks\"\n.globl example_end\nexample_end: .byte 0\n.text");
extern const uint8_t example[], example_end[];
enum { FIRMWARE = 3 * BLOCK, PROGRAMS = 2 * BLOCK, WHOLE = 512 + FIRMWARE + PROGRAMS, ROOM = 4 * BLOCK };
#define NEW_FIRMWARE (example + 512)
#define NEW_PROGRAMS (example + 512 + FIRMWARE)
static uint8_t old_firmware[FIRMWARE];

// ---- What outlives a start ----

enum { NEVER = -1, END_POWER = 1, END_RESTART, END_CRASH };
typedef struct { uint32_t seq, state; } entry_t;
static const entry_t blank = {0xFFFFFFFF, 0xFFFFFFFF};
static struct {
    entry_t entry[2];           // otadata
    uint8_t app[2][ROOM], programs[2][ROOM];
    note_t note;
    bool noted;
} flash;
static int steps, cut_at = NEVER; // the power goes just before this erase or write
static int bad_block = NEVER;   // of the new firmware: it cannot be written
static int last_end;           // how the start before this one has ended
static jmp_buf out;

static int steps_since_save, most_unsaved; // how long something that the owner changes can wait

static void step_of_flash(void)
{
    if (steps++ == cut_at) longjmp(out, END_POWER);
    if (++steps_since_save > most_unsaved) most_unsaved = steps_since_save;
}

static void set_entry(int i, uint32_t seq, uint32_t state)
{
    step_of_flash(), flash.entry[i] = blank;
    step_of_flash(), flash.entry[i] = (entry_t){seq, state};
}

static bool usable(int i) { return flash.entry[i].seq != blank.seq && flash.entry[i].state != ESP_OTA_IMG_INVALID && flash.entry[i].state != ESP_OTA_IMG_ABORTED; }
static int slot_in(int i) { return (int)((flash.entry[i].seq - 1) % 2); }
static int in_force(void) { return usable(0) && (!usable(1) || flash.entry[0].seq > flash.entry[1].seq) ? 0 : usable(1) ? 1 : -1; }
static bool is_new(int slot) { return !memcmp(flash.app[slot], NEW_FIRMWARE, FIRMWARE); }
static bool whole(int slot) { return is_new(slot) || !memcmp(flash.app[slot], old_firmware, FIRMWARE); }

static int bootloader(void)
{
    for (int i = 0; i < 2; ++i) if (flash.entry[i].seq != blank.seq && flash.entry[i].state == ESP_OTA_IMG_PENDING_VERIFY) set_entry(i, flash.entry[i].seq, ESP_OTA_IMG_ABORTED);
    const int i = in_force();
    const bool first = flash.entry[0].seq == blank.seq && flash.entry[1].seq == blank.seq;
    int slot = i < 0 ? 0 : slot_in(i);
    if (i >= 0 && flash.entry[i].state == ESP_OTA_IMG_NEW) set_entry(i, flash.entry[i].seq, ESP_OTA_IMG_PENDING_VERIFY);
    if (!whole(slot)) slot = 1 - slot;
    CHECK(whole(slot)); // otherwise nothing starts any more
    if (first) set_entry(0, (uint32_t)slot + 1, ESP_OTA_IMG_VALID);
    return slot;
}

// ---- ESP-IDF ----

static int here;                // the slot of the version that runs
static const esp_partition_t apps[] = {{.subtype = ESP_PARTITION_SUBTYPE_APP_OTA_MIN, .size = ROOM}, {.subtype = ESP_PARTITION_SUBTYPE_APP_OTA_MIN + 1, .size = ROOM}};
static const esp_partition_t places[] = {{.size = ROOM}, {.size = ROOM}}, entries = {.type = ESP_PARTITION_TYPE_DATA, .size = 2 * BLOCK};
static uint8_t *bytes_of(const esp_partition_t *p)
{
    return p == &apps[0] ? flash.app[0] : p == &apps[1] ? flash.app[1] : p == &places[0] ? flash.programs[0] : flash.programs[1];
}
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    if (type == ESP_PARTITION_TYPE_DATA) return subtype == ESP_PARTITION_SUBTYPE_DATA_OTA && !label ? &entries : NULL;
    return label ? NULL : &apps[subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN];
}
const esp_partition_t *programs_place(int slot) { return &places[slot]; }
esp_err_t esp_partition_read(const esp_partition_t *p, size_t at, void *to, size_t size)
{
    if (p != &entries) return memcpy(to, bytes_of(p) + at, size), ESP_OK;
    CHECK(at % BLOCK == 0 && at < 2 * BLOCK && size == sizeof(esp_ota_select_entry_t));
    *(esp_ota_select_entry_t *)to = (esp_ota_select_entry_t){.ota_seq = flash.entry[at / BLOCK].seq, .ota_state = flash.entry[at / BLOCK].state};
    return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t size)
{
    CHECK(p != &apps[here] && p != &places[here] && at % BLOCK == 0 && size == BLOCK && at + size <= ROOM);
    step_of_flash();
    memset(bytes_of(p) + at, 0xFF, size);
    return ESP_OK;
}
esp_err_t esp_partition_write(const esp_partition_t *p, size_t at, const void *from, size_t size)
{
    if (p == &entries) { // without erasing it first, a write can only clear bits
        entry_t *const e = &flash.entry[at / BLOCK];
        uint32_t to;
        memcpy(&to, from, sizeof(to));
        CHECK(at % BLOCK == offsetof(esp_ota_select_entry_t, ota_state) && size == sizeof(to) && (e->state & to) == to);
        step_of_flash();
        e->state &= to;
        return ESP_OK;
    }
    CHECK(p != &apps[here] && p != &places[here] && at + size <= ROOM && bytes_of(p)[at] == 0xFF);
    step_of_flash();
    if (p != &apps[1 - here] || (int)(at / BLOCK) != bad_block) memcpy(bytes_of(p) + at, from, size);
    return ESP_OK;
}
const esp_partition_t *esp_ota_get_running_partition(void) { return &apps[here]; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *unused) { return (void)unused, &apps[1 - here]; }
const esp_partition_t *esp_ota_get_boot_partition(void) { return &apps[in_force() < 0 ? 0 : slot_in(in_force())]; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *state)
{
    for (int i = 0; i < 2; ++i) if (flash.entry[i].seq != blank.seq && &apps[slot_in(i)] == p) return *state = (esp_ota_img_states_t)flash.entry[i].state, ESP_OK;
    return ESP_FAIL;
}
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    const int slot = (int)(p - apps), i = in_force();
    if (!whole(slot)) return ESP_FAIL;
    uint32_t seq = (uint32_t)slot + 1;
    while (i >= 0 && seq <= flash.entry[i].seq) seq += 2;
    set_entry(i < 0 ? 0 : 1 - i, seq, ESP_OTA_IMG_NEW); // always the one that is not in force
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    const int i = in_force();
    if (i < 0) return ESP_FAIL;
    if (flash.entry[i].state != ESP_OTA_IMG_VALID) set_entry(i, flash.entry[i].seq, ESP_OTA_IMG_VALID);
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_invalid_rollback(void)
{
    const int i = in_force();
    if (i < 0 || !usable(1 - i) || !whole(slot_in(1 - i))) return ESP_FAIL;
    set_entry(i, flash.entry[i].seq, ESP_OTA_IMG_INVALID);
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) { return esp_ota_mark_app_invalid_rollback() == ESP_OK ? esp_restart(), ESP_OK : ESP_FAIL; }
esp_err_t esp_ota_get_partition_description(const esp_partition_t *unused, esp_app_desc_t *d) { return (void)unused, *d = (esp_app_desc_t){""}, ESP_OK; }

const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t old = {"2026-12-28.1530-7b11be9"}, new = {"2026-12-29.0001-aaaaaaa"};
    return is_new(here) ? &new : &old;
}
static void (*at_restart)(void);
esp_err_t esp_register_shutdown_handler(void (*handler)(void)) { return at_restart = handler, ESP_OK; }
void esp_restart(void)
{
    if (at_restart) at_restart();
    longjmp(out, END_RESTART);
}
void settings_save(void) { steps_since_save = 0; }
void accounts_save(void) {}
static int short_starts;        // network.c counts them, except the planned ones. After a few, the panel goes on without Wi-Fi
static bool wifi_off;
void network_count_anew(void) { short_starts = 0; }
void network_restart_panel(void) { short_starts = 0, esp_restart(); }
void esp_system_abort(const char *unused) { (void)unused, longjmp(out, END_CRASH); }
esp_reset_reason_t esp_reset_reason(void) { return last_end == END_POWER ? ESP_RST_POWERON : last_end == END_RESTART ? ESP_RST_SW : ESP_RST_PANIC; }
const char *status_last_start(void) { return last_end == END_CRASH ? "CRASH" : "restarted by the program"; }
int64_t esp_timer_get_time(void) { return running; }
static int64_t timer_at;
esp_err_t esp_timer_create(const esp_timer_create_args_t *how, esp_timer_handle_t *timer) { return *timer = how->callback, ESP_OK; }
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t after) { return timer_at = running + (int64_t)after, timer == on_hang ? ESP_OK : ESP_FAIL; }

esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *nvs) { return (void)mode, *nvs = 1, strcmp(space, "panel") ? ESP_FAIL : ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t nvs, const char *key, void *to, size_t *size)
{
    CHECK(nvs == 1 && !strcmp(key, "update") && *size == sizeof(note_t));
    if (flash.noted) memcpy(to, &flash.note, sizeof(note_t));
    return flash.noted ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_set_blob(nvs_handle_t nvs, const char *key, const void *from, size_t size)
{
    CHECK(nvs == 1 && !strcmp(key, "update") && size == sizeof(note_t));
    step_of_flash();
    memcpy(&flash.note, from, size), flash.noted = true;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t nvs) { return (void)nvs, ESP_OK; }
void nvs_close(nvs_handle_t nvs) { (void)nvs; }

// ---- The panel ----

typedef enum { WORKS, LACKS, CRASHES, CRASHES_LATER, HANGS_ON_TRIAL, HAS_A_SILENT_CHIP, CHIP_IS_DEAD } habit_t;
static habit_t habit;           // of the new version
static unsigned able = ALL, lacking; // what the old one can do, and what the new one cannot
static int silent_starts;        // the Wi-Fi chip misses so many. Then the panel starts again (network.c)
static unsigned can_now(void) { return is_new(here) && habit == LACKS ? able & ~lacking : able; }
void display_get_status(display_status_t *s) { *s = (display_status_t){.measured = can_now() & SCREEN}; }
void touch_get_status(touch_status_t *s) { *s = (touch_status_t){.found = can_now() & TOUCH}; }
static bool settings_lost;      // SAVED stands for the settings and not for the accounts
bool settings_found(void) { return !settings_lost || can_now() & SAVED; }
bool accounts_found(void) { return settings_lost || can_now() & SAVED; }
static bool numbers_saved;
void accounts_save_soon(void) { numbers_saved = true; }
void network_get_status(network_status_t *s) { *s = (network_status_t){.online = !wifi_off && can_now() & WIFI, .heard = can_now() & ROUTER}; }
bool server_answers(void) { return running += 100000, can_now() & SERVER; }

static void forget(void)        // what a start does to the memory
{
    free(file);
    file = NULL, have = all = 0, note = (note_t){.must = ALL}, on_trial = leaving = false, drawn_at = 0;
    step = NOTHING, percent = 0, rejected = NULL, over = 0, timer_at = 0, running = 1500000;
    if (last_end == END_POWER) memset(&kept, 0x5A, sizeof(kept)), short_starts = 0;
    numbers_saved = false, at_restart = NULL;
}

// Sends the file as the page does. Returns the problem, or NULL
static const char *send_file(const uint8_t *from, size_t size, size_t piece)
{
    const char *problem;
    for (size_t at = 0; at < size;) {
        const size_t n = size - at < piece ? size - at : piece;
        uint8_t *const to = update_place(at, size, n, &problem);
        if (to) memcpy(to, from + at, n), problem = update_add(n);
        if (problem) return problem;
        CHECK(update_wanted(size) == at + n);
        at = update_wanted(size);
    }
    return NULL;
}

static int send_at = 20;        // seconds after the start

// One start of the panel. It ends by itself, or its power is switched off after so many seconds
static int start(int seconds, bool update)
{
    static bool sent;
    sent = !update;
    forget();
    const int end = setjmp(out);
    if (end) return last_end = end;
    here = bootloader();
    update_start();
    update_load();
    wifi_off = short_starts >= (last_end == END_CRASH ? 6 : 3); // begin_wifi()
    if (!wifi_off) ++short_starts;
    if (is_new(here) && (habit == CRASHES || (habit == CRASHES_LATER && !on_trial))) esp_system_abort("");
    while (running < seconds * 1000000LL) {
        running += 1000000;
        update_news(false);
        if (timer_at && running >= timer_at) on_hang(NULL);
        if (is_new(here) && habit == HANGS_ON_TRIAL && on_trial) continue;
        const bool silent = habit == CHIP_IS_DEAD || (is_new(here) && habit == HAS_A_SILENT_CHIP && silent_starts > 0);
        if (silent && !wifi_off && running > 15000000) --silent_starts, esp_restart();
        if (!wifi_off && running > 96000000) short_starts = 0;
        update_keep();
        if (!sent && running > send_at * 1000000LL) {
            sent = true;
            CHECK(!send_file(example, WHOLE, 5000));
        }
    }
    return last_end = END_POWER;
}

static void first_flash(void)   // over the cable
{
    memset(&flash, 0xFF, sizeof(flash));
    memcpy(flash.app[0], old_firmware, FIRMWARE);
    flash.noted = false;
    last_end = END_POWER, cut_at = bad_block = NEVER, steps = 0, able = ALL, habit = WORKS;
}

static update_t told;           // what the page shows
static const char *text(void) { return update_get(&told), told.problem; }

// ---- Tests ----

static void test_files(void)
{
    static uint8_t f[WHOLE];
    update_head_t *const h = (update_head_t *)f;
#define SAYS(size, words) do { const char *const p = send_file(f, size, UPDATE_PIECE); CHECK(p && strstr(p, words)); CHECK(step == NOTHING); memcpy(f, example, WHOLE); } while (0)
    first_flash(), forget(), here = 0;
    memcpy(f, example, WHOLE);
    h->mark[0] ^= 1; SAYS(WHOLE, "This is no update");
    h->version[31] = 'x'; SAYS(WHOLE, "This is no update");
    h->firmware += 1; SAYS(WHOLE, "This is no update");
    h->programs = MOST_PROGRAMS + BLOCK; SAYS(WHOLE, "This is no update");
    SAYS(511, "This is no update");
    SAYS(WHOLE - 1, "not complete");
    strcpy(h->version, "2026-12-28.1530-0000000"); SAYS(WHOLE, "already has this version");
    strcpy(h->version, "2026-12-28.1529-ffffffff"); SAYS(WHOLE, "or a newer one");
    const char *problem;
    CHECK(!update_place(0, MOST + 1, UPDATE_PIECE, &problem) && strstr(problem, "This is no update"));
    CHECK(!update_place(0, 0, 0, &problem) && strstr(problem, "This is no update"));
    no_memory = true, free(file), file = NULL;
    CHECK(!update_place(0, WHOLE, 5000, &problem) && strstr(problem, "too little memory"));
    no_memory = false;

    // Pieces come twice, too early, or from another file
    uint8_t *to = update_place(0, WHOLE, 5000, &problem);
    CHECK(to == file && !problem);
    memcpy(to, f, 5000);
    CHECK(update_wanted(WHOLE) == 0 && !update_add(5000) && update_wanted(WHOLE) == 5000);
    CHECK(!update_place(10000, WHOLE, 5000, &problem) && !problem && update_wanted(WHOLE) == 5000);
    CHECK(!update_place(5000, WHOLE + 1, 5000, &problem) && !problem && update_wanted(WHOLE + 1) == 0); // that one has to begin at its first byte
    CHECK(!update_place(5000, WHOLE, WHOLE, &problem) && !problem);
    CHECK(update_place(0, WHOLE, 5000, &problem) == file && update_wanted(WHOLE) == 0); // somebody begins again
    CHECK(!send_file(f, WHOLE, 5000) && step == INSTALLING && update_wanted(WHOLE) == WHOLE);
    CHECK(!update_place(WHOLE - 100, WHOLE, 100, &problem) && !problem && update_wanted(WHOLE) == WHOLE); // the last answer got lost
    CHECK(!update_place(0, WHOLE + 1, 5000, &problem) && problem && strstr(problem, "busy"));
    CHECK(!update_place(0, WHOLE, 5000, &problem) && problem && strstr(problem, "busy")); // another file of the same size
    CHECK(!strncmp(update_news(true), "Installing an update, 0%", 40));

    // Any bit of the head and any byte behind it counts
    for (int i = 0; i < 1000 + WHOLE / 97; ++i) {
        const size_t byte = i < 128 ? (size_t)i : i < 1000 ? 128 + (size_t)rand() % 384 : 512 + (size_t)(i - 1000) * 97 % (WHOLE - 512);
        memcpy(file, f, WHOLE);
        file[byte] ^= (uint8_t)(1 << rand() % 8);
        const char *const p = check((const update_head_t *)file);
        CHECK(p && strstr(p, byte < 512 ? "not made for this panel" : "damaged on the way"));
    }
    memcpy(file, f, WHOLE);
    CHECK(!check((const update_head_t *)file));
}

static void test_good_update(void)
{
    first_flash();
    most_unsaved = 0;
    CHECK(start(300, true) == END_RESTART && percent == 100 && here == 0 && numbers_saved && !memcmp(flash.programs[1], NEW_PROGRAMS, PROGRAMS));
    CHECK(most_unsaved < 10);   // a block has 5 steps. What the owner changes meanwhile must not wait for the end
    CHECK(flash.note.must == ALL && !strcmp(flash.note.version, "2026-12-29.0001-aaaaaaa"));
    CHECK(start(30, false) == END_POWER && here == 1 && on_trial && !strcmp(update_news(true), "Trying the new version")); // the plug is pulled
    CHECK(start(30, false) == END_POWER && here == 0 && !on_trial && strstr(text(), "2026-12-29.0001-aaaaaaa did not work: the panel was switched off too early. The panel goes on"));
    CHECK(!strcmp(update_news(false), "The update did not work") && !update_news(true));
    CHECK(start(4000, false) == END_POWER && strstr(text(), "switched off too early") && !update_news(false)); // the page says it until the next one
    const int before = steps;
    CHECK(start(300, true) == END_RESTART && steps - before < 12); // what is there already is not written again
    CHECK(start(300, false) == END_RESTART && here == 1 && running < 63000000 && running > 60000000);
    CHECK(start(30, false) == END_POWER && here == 1 && !on_trial && !text()[0] && !strcmp(told.step, "done") && !strcmp(update_news(false), "The new version is installed"));
    CHECK(flash.entry[in_force()].state == ESP_OTA_IMG_VALID && flash.app[0][0] == old_firmware[0]);
    CHECK(start(30, false) == END_POWER && here == 1 && !text()[0] && !told.step[0] && !update_news(false));
}

static void test_bad_updates(void)
{
    static const habit_t habits[] = {CRASHES, HANGS_ON_TRIAL, CRASHES_LATER};
    static const char *const words[] = {": it stopped (CRASH).", ": it stopped (CRASH).", ": it crashed five times in a row."};
    static const int needs[] = {2, 2, 8}; // starts until the old one runs again. The last is one that installs, one on trial, five crashes, and the way back
    for (int i = 0; i < 3; ++i) {
        first_flash();
        habit = habits[i];
        CHECK(start(300, true) == END_RESTART);
        int starts = 1;
        while (start(400, false) != END_POWER && starts < 20) ++starts;
        CHECK(here == 0 && !on_trial && strstr(text(), words[i]) && starts == needs[i] && short_starts <= 2); // with Wi-Fi
    }
    for (int i = 0; i < 7; ++i) {
        const int bit = i % 6 ? i : i ? 2 : 0; // what is saved comes twice: the accounts, and at last the settings
        settings_lost = i == 6;
        first_flash();
        habit = LACKS, lacking = 1U << bit;
        CHECK(start(300, true) == END_RESTART && start(400, false) == END_RESTART && running > 300000000 && running < 303000000);
        CHECK(start(30, false) == END_POWER && here == 0 && strstr(text(), lacks[bit]));
        // What the old version could not do either, the new one need not do. But without Wi-Fi or its page, nobody could send the next one
        first_flash();
        habit = LACKS, able = ALL & ~lacking;
        CHECK(start(300, true) == END_RESTART && start(400, false) == END_RESTART && start(30, false) == END_POWER);
        CHECK(here == !(lacking & (WIFI | SERVER)) && !on_trial && (here ? !text()[0] : !!strstr(text(), "did not work")));
    }
    settings_lost = false;
    // Meanwhile the version before got broken, too. Then the new one stays, and the page does not say that the other one goes on
    first_flash();
    habit = LACKS, lacking = TOUCH;
    CHECK(start(300, true) == END_RESTART);
    flash.app[0][100] ^= 1;
    CHECK(start(400, false) == END_POWER && here == 1 && !on_trial && strstr(text(), "did not work: its touch") && !strstr(text(), "version before"));
    first_flash();
    bad_block = 1;
    CHECK(start(300, true) == END_POWER && here == 0 && strstr(text(), "could not write the update") && !told.step[0] && !strcmp(update_news(false), "The update did not work"));
    first_flash();
    bad_block = 1;
    CHECK(start(3650, true) == END_POWER && here == 0 && !update_news(false)); // no news after an hour
    first_flash();
    bad_block = 1, send_at = 5000;
    CHECK(start(8500, true) == END_POWER && !strcmp(update_news(false), "The update did not work")); // but for an hour, however long the panel has been on
    bad_block = NEVER, send_at = 20;
    CHECK(start(300, true) == END_RESTART && start(300, false) == END_RESTART && start(30, false) == END_POWER && here == 1);
}

// Up to three starts without the Wi-Fi chip say nothing about the new version
static void test_silent_chip(void)
{
    for (int n = 1; n <= 4; ++n) {
        first_flash();
        habit = HAS_A_SILENT_CHIP, silent_starts = n;
        CHECK(start(300, true) == END_RESTART);
        for (int i = 0; i < n; ++i) CHECK(start(300, false) == END_RESTART && here == 1 && on_trial && running < 17000000);
        if (n <= 3) CHECK(start(300, false) == END_RESTART && here == 1 && running > 60000000 && start(30, false) == END_POWER && here == 1 && !on_trial && !strcmp(update_news(false), "The new version is installed"));
        else CHECK(start(30, false) == END_POWER && here == 0 && strstr(text(), "did not work: it stopped (restarted by the program). The panel goes on"));
    }
    first_flash();              // the next try has all its chances again
    habit = HAS_A_SILENT_CHIP, silent_starts = 4;
    CHECK(start(300, true) == END_RESTART);
    for (int i = 0; i < 4; ++i) CHECK(start(300, false) == END_RESTART && here == 1);
    silent_starts = 3;
    CHECK(start(300, true) == END_RESTART && here == 0);
    for (int i = 0; i < 3; ++i) CHECK(start(300, false) == END_RESTART && here == 1 && on_trial);
    CHECK(start(300, false) == END_RESTART && start(30, false) == END_POWER && here == 1 && !on_trial);
    first_flash();              // later on, such a start costs nothing at all
    CHECK(start(300, true) == END_RESTART && start(300, false) == END_RESTART);
    habit = CHIP_IS_DEAD;       // but after three of them, the panel goes on without it
    for (int i = 0; i < 3; ++i) CHECK(start(300, false) == END_RESTART && here == 1 && !on_trial);
    CHECK(start(30, false) == END_POWER && here == 1 && wifi_off && !text()[0]);
    first_flash();              // it dies on trial: the version before comes back, and goes on without it, too
    CHECK(start(300, true) == END_RESTART);
    habit = CHIP_IS_DEAD;
    int starts = 0;
    while (start(400, false) == END_RESTART && starts < 20) ++starts;
    CHECK(starts == 6 && here == 0 && wifi_off && strstr(text(), "did not work"));
}

// The power goes at every step of an update. Afterwards one of the two runs, no longer on trial, and the next update works
static void test_power_cuts(int without_chip)
{
    int old = 0, new = 0, silent = 0;
    for (int at = 0;; ++at) {
        first_flash();
        if (without_chip) habit = HAS_A_SILENT_CHIP, silent_starts = without_chip;
        cut_at = at;
        bool updated = false;
        int starts = 0;
        for (; starts < 9; ++starts, updated = true) if (start(400, !updated) == END_POWER && running > 350000000) break; // nothing more happens
        if (steps <= at) break; // the whole story has fewer steps
        CHECK(starts < 9 && !on_trial && whole(here));
        const char *const said = text();
        ++*(is_new(here) ? &new : &old);
        silent += !is_new(here) && !said[0];
        CHECK(!said[0] || (!is_new(here) && strstr(said, "switched off too early")));
        cut_at = NEVER, silent_starts = 0;
        if (is_new(here)) continue;
        CHECK(start(300, true) == END_RESTART && start(300, false) == END_RESTART && start(30, false) == END_POWER && is_new(here) && !text()[0]);
    }
    CHECK(old > 20 && new >= 1 && silent < 6);
    printf("update: the power went at %d steps, with %d starts without the Wi-Fi chip. %d times the old version went on (%d times without a word), %d times the new one\n",
           old + new, without_chip, old, silent, new);
}

int main(void)
{
    CHECK(example_end - example == WHOLE);
    for (int i = 0; i < FIRMWARE; ++i) old_firmware[i] = (uint8_t)(i * 7 % 253);
    test_files();
    test_good_update();
    test_bad_updates();
    test_silent_chip();
    test_power_cuts(0);
    test_power_cuts(2);
    printf(failures ? "update: FAILED\n" : "update: all right\n");
    return failures != 0;
}
