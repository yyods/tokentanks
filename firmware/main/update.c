#include "update.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "accounts.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_flash_partitions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/sha256.h"
#include "network.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "programs.h"
#include "server.h"
#include "settings.h"
#include "status.h"
#include "touch.h"

static const char *TAG = "update";

enum { BLOCK = 4096, MOST_FIRMWARE = 3 << 20, MOST_PROGRAMS = 8 << 20, MOST = sizeof(update_head_t) + MOST_FIRMWARE + MOST_PROGRAMS };
enum { TRIAL = 60, TRIAL_ENDS = 300, HANGS = 360, CALM = 600, NEWS = 3600 }; // seconds since the start
_Static_assert(sizeof(update_head_t) == 512 && offsetof(update_head_t, signature) == 128, "the file has another form");

// What a version can do. Each has its words for the case that a new one cannot
enum { SCREEN = 1, TOUCH = 2, SAVED = 4, WIFI = 8, ROUTER = 16, SERVER = 32, ALL = 63 };
static const char *const lacks[] = {
    "its screen did not work", "its touch screen did not work", "it could not read the saved settings or accounts",
    "it did not get into the Wi-Fi", "the router did not answer", "its settings page did not answer",
};

// For the version that runs after the restart. Both read and write it, so it never changes. Another form needs another key
typedef struct {
    char version[32];             // the new one, or empty: there is nothing to tell
    char why[128];                // it did not work, or empty
    uint8_t slot;                 // where it is
    uint8_t must;                 // what it has to be able to do: whatever this one could do just before. 0: the owner has been told how it ended
} note_t;
static note_t note = {.must = ALL};

// Survives a crash, but not a power cut. Another version may have written it, so a change needs another MARK
enum { MARK = 0x55504432 };
static RTC_NOINIT_ATTR struct { uint32_t mark, crashes, chances, fault, fault_slot; } kept;
enum { CRASH_AT_START = 256, HANG_ON_TRIAL = 512, CRASH_AFTERWARDS = 1024 }; // debug: faults. Those below are bits of the list above

static const esp_partition_t *me;
static volatile bool on_trial;
static bool leaving;              // everything is saved in the keeper's next round, and then the panel starts again
static volatile uint32_t drawn_at; // when the home screen last asked for news, in seconds since the start

static SemaphoreHandle_t mutex;   // guards what follows
static enum { NOTHING, INSTALLING, TRYING, DONE, FAILED } step;
static int percent;
static const char *rejected;      // why the file that came last was not installed
static int64_t over;              // when that was, in seconds since the start

#define LOCKED(...) do { xSemaphoreTake(mutex, portMAX_DELAY); __VA_ARGS__; xSemaphoreGive(mutex); } while (0)

static int64_t seconds(void) { return esp_timer_get_time() / 1000000; }
static int slot_of(const esp_partition_t *p) { return p->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN; }
int update_slot(void) { return slot_of(me); }
bool update_on_trial(void) { return on_trial; }

static esp_err_t save_note(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("panel", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(nvs, "update", &note, sizeof(note));
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

// ---- The file, in the web server's task ----

static uint8_t *file;             // stays from the first update on: there is enough PSRAM
static size_t have, all;          // bytes that are there, and that there will be
static const char NO_UPDATE[] = "This is no update for the panel. The name of an update ends with .tokentanks.";

static const char *problem_of(const update_head_t *h)
{
    if (memcmp(h->mark, "TokTank1", 8) || h->version[31] || h->firmware % BLOCK || h->programs % BLOCK
        || h->firmware > MOST_FIRMWARE || h->programs > MOST_PROGRAMS) return NO_UPDATE;
    if (all != sizeof(*h) + h->firmware + h->programs) return "The file is not complete. Copy it to this device again.";
    // A version begins with the time of its commit, such as 2026-12-28.1530. An old file could bring back an old weakness
    const int newer = strncmp(h->version, esp_app_get_description()->version, 15);
#if CONFIG_TOKENTANKS_DEBUG
    if (!newer) return NULL; // so that one build is enough for all tests
#endif
    return newer > 0 ? NULL : "The panel already has this version, or a newer one.";
}

uint8_t *update_place(size_t at, size_t of, size_t size, const char **problem)
{
    int now;
    LOCKED(now = step);
    *problem = NULL;
    if (now == INSTALLING && of == all && at) return NULL; // the answer to the last piece got lost, and the page sends it again. A first one is another file
    if (now == INSTALLING || now == TRYING) {
        *problem = "The panel is busy with an update. Try again in a few minutes.";
    } else if (!at) {
        have = 0, all = of;
        if (!file) file = heap_caps_malloc(MOST, MALLOC_CAP_SPIRAM);
        if (size < sizeof(update_head_t) || of > MOST) *problem = NO_UPDATE;
        else if (!file) *problem = "The panel has too little memory. Unplug it, plug it in again, and then try again.";
    }
    return !*problem && file && size && of == all && at == have && size <= all - at ? file + at : NULL;
}

const char *update_add(size_t size)
{
    const char *const problem = have ? NULL : problem_of((const update_head_t *)file);
    if (problem) return problem;
    have += size;
    LOCKED(rejected = NULL; percent = 0; if (have == all) step = INSTALLING);
    return NULL;
}

size_t update_wanted(size_t of) { return of == all ? have : 0; }

// ---- Installing, in the keeper's task ----

static const char *check(const update_head_t *h)
{
    extern const uint8_t key[] asm("_binary_update_key_der_start"), end[] asm("_binary_update_key_der_end");
    const mbedtls_pk_rsassa_pss_options how = {.mgf1_hash_id = MBEDTLS_MD_SHA256, .expected_salt_len = 32};
    uint8_t sum[32];
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int err = mbedtls_sha256((const uint8_t *)h, offsetof(update_head_t, signature), sum, 0);
    if (!err) err = mbedtls_pk_parse_public_key(&pk, key, (size_t)(end - key));
    if (!err) err = mbedtls_pk_verify_ext(MBEDTLS_PK_RSASSA_PSS, &how, &pk, MBEDTLS_MD_SHA256, sum, sizeof(sum), h->signature, sizeof(h->signature));
    mbedtls_pk_free(&pk);
    if (err) {
        ESP_LOGE(TAG, "The signature is not right: -0x%04x", (unsigned)-err);
        return "This file was not made for this panel, so it was not installed.";
    }
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    err = mbedtls_sha256_starts(&c, 0);
    for (size_t at = sizeof(*h); !err && at < all; at += 65536) {
        err = mbedtls_sha256_update(&c, file + at, all - at < 65536 ? all - at : 65536);
        vTaskDelay(1); // the computers' riddles need the same part of the chip, and the display the same memory
    }
    if (!err) err = mbedtls_sha256_finish(&c, sum);
    mbedtls_sha256_free(&c);
    return err || memcmp(sum, h->sum, sizeof(sum)) ? "The file was damaged on the way. Send it again." : NULL;
}

static bool is_there(const esp_partition_t *in, size_t at, const uint8_t *block)
{
    uint8_t some[1024];
    for (size_t i = 0; i < BLOCK; i += sizeof(some))
        if (esp_partition_read(in, at + i, some, sizeof(some)) != ESP_OK || memcmp(some, block + i, sizeof(some))) return false;
    return true;
}

// What is there already is left alone. Flash takes data from the PSRAM only in bits of 32 bytes, so it goes over the stack
static bool write_part(const esp_partition_t *to, const uint8_t *from, size_t size, size_t *done)
{
    uint8_t some[1024];
    for (size_t at = 0; at < size; at += BLOCK) {
        for (int tries = 0; !is_there(to, at, from + at); ++tries) {
            if (tries == 3) return false;
            esp_err_t err = esp_partition_erase_range(to, at, BLOCK);
            for (size_t i = 0; err == ESP_OK && i < BLOCK; i += sizeof(some))
                err = esp_partition_write(to, at + i, memcpy(some, from + at + i, sizeof(some)), sizeof(some));
            vTaskDelay(pdMS_TO_TICKS(50)); // about 12 blocks a second, as in the load test: the display and the Wi-Fi can take that
        }
        vTaskDelay(1);
        *done += BLOCK;
        LOCKED(percent = (int)(*done * 100 / (all - sizeof(update_head_t))));
        settings_save(), accounts_save(); // what the owner changes meanwhile. Until the end, the keeper gets no turn for that
    }
    return true;
}

static unsigned working(void)
{
    display_status_t picture;
    touch_status_t touch;
    network_status_t net;
    display_get_status(&picture);
    touch_get_status(&touch);
    network_get_status(&net);
    unsigned can = 0;
    if (picture.measured && seconds() - drawn_at < 3) can |= SCREEN;
    if (touch.found) can |= TOUCH;
    if (settings_found() && accounts_found()) can |= SAVED;
    if (net.online) can |= WIFI;
    if (net.online && net.heard) can |= ROUTER;
    if (net.online && server_answers()) can |= SERVER;
    return can;
}

static const char *install(void)
{
    const update_head_t *const h = (const update_head_t *)file;
    const char *const problem = check(h);
    if (problem) return problem;
    const esp_partition_t *const to = esp_ota_get_next_update_partition(NULL), *const programs = programs_place(slot_of(to));
    ESP_LOGI(TAG, "Installing %s in slot %d", h->version, slot_of(to));

    // The bootloader has two entries, and ESP-IDF always writes over the one that is not in force. If the bootloader could not load
    // the version in force, it took this one, and then that would be this one's own. So this one has to be in force first
    if (esp_ota_get_boot_partition() != me || esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
        esp_ota_set_boot_partition(me);
        esp_ota_mark_app_valid_cancel_rollback();
    }
    note = (note_t){.slot = (uint8_t)slot_of(to), .must = ALL};
    memcpy(note.version, h->version, sizeof(note.version));
    save_note(); // in case the power fails from here on
    size_t done = 0;
    const uint8_t *const firmware = file + sizeof(*h);
    bool good = programs && write_part(programs, firmware + h->firmware, h->programs, &done) && write_part(to, firmware, h->firmware, &done);
    unsigned can = 0;
    for (int i = 0; i < 3; ++i) vTaskDelay(pdMS_TO_TICKS(1000)), can |= working(); // a single look can miss something
    note.must = (uint8_t)(can | WIFI | SERVER); // the update came that way, and the next one has to
    good = good && save_note() == ESP_OK && esp_ota_set_boot_partition(to) == ESP_OK; // this checks the firmware in the flash once more
    if (good) return NULL;
    note = (note_t){0};
    save_note();
    return "The panel could not write the update into its flash memory. It goes on as before. Send it again.";
}

// ---- The trial ----

static void judge(int64_t now)
{
    unsigned missing = note.must & ~working();
#if CONFIG_TOKENTANKS_DEBUG
    if (kept.fault_slot == (uint32_t)update_slot()) missing |= note.must & kept.fault & ALL;
#endif
    if (!missing && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        // From now on it may save, and then the panel starts once more. Some faults show only at the second start. They have to
        // show now, while the version before is still there, and not in a month
        ESP_LOGI(TAG, "The new version works");
        on_trial = false;
        leaving = true;
        return;
    }
    if (now < TRIAL_ENDS) return;
    strlcpy(note.why, missing ? lacks[__builtin_ctz(missing)] : "it could not write into its flash memory", sizeof(note.why));
    ESP_LOGE(TAG, "The new version does not work: %s", note.why);
    save_note();
    if (esp_ota_mark_app_invalid_rollback() == ESP_OK) network_restart_panel();
    on_trial = false; // there is no whole version to go back to, and this one is better than none
    LOCKED(step = FAILED);
}

static void on_hang(void *unused)
{
    (void)unused;
    if (on_trial) esp_system_abort("the trial of a new version did not end");
}

// The Wi-Fi chip can miss a start, and then the panel starts again by itself (network.c). That says nothing about a new version. So
// on trial, up to three starts that end with a restart by the program do not count. The bootloader changes the state of a
// new version to "pending", and would now take that for a failure. This changes it back to "new". In the flash, that only clears a
// bit. So nothing has to be erased, and a power cut leaves one of the two
static void before_restart(void)
{
    const esp_partition_t *const entries = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (!entries || kept.chances >= 3) return;
    ++kept.chances;
    network_count_anew(); // otherwise the third new trial would have to do without Wi-Fi
    for (size_t at = 0; at < 2 * BLOCK; at += BLOCK) {
        esp_ota_select_entry_t entry;
        if (esp_partition_read(entries, at, &entry, sizeof(entry)) != ESP_OK || entry.ota_state != ESP_OTA_IMG_PENDING_VERIFY) continue;
        entry.ota_state = ESP_OTA_IMG_NEW;
        esp_partition_write(entries, at + offsetof(esp_ota_select_entry_t, ota_state), &entry.ota_state, sizeof(entry.ota_state));
    }
}

void update_start(void)
{
    mutex = xSemaphoreCreateMutex();
    assert(mutex);
    me = esp_ota_get_running_partition();
    // Any state but "valid" is a trial, also one that a power cut has left half written. But if the bootloader could not load the
    // version in force and took this one, this one has proven itself long ago
    esp_ota_img_states_t state;
    on_trial = esp_ota_get_boot_partition() == me && esp_ota_get_state_partition(me, &state) == ESP_OK && state != ESP_OTA_IMG_VALID;
    if (on_trial) {
        step = TRYING;
        // In case even the keeper hangs. What hangs before this line, the bootloader's own watchdog ends after 9 seconds
        const esp_timer_create_args_t end = {.callback = on_hang, .name = "trial"};
        esp_timer_handle_t timer;
        ESP_ERROR_CHECK(esp_timer_create(&end, &timer));
        ESP_ERROR_CHECK(esp_timer_start_once(timer, HANGS * 1000000LL));
    }

    // The bootloader takes back only a version on trial. One that crashes later at every start, nobody could reach any more
    const esp_reset_reason_t r = esp_reset_reason();
    const bool crashed = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
    if (kept.mark != MARK) kept = (typeof(kept)){.mark = MARK};
    if (!on_trial) kept.chances = 0;
    kept.crashes = crashed ? kept.crashes + 1 : 0;
    if (kept.crashes >= 5) {
        kept.crashes = 0;
        if (esp_ota_mark_app_invalid_rollback() == ESP_OK) { // only if there is a whole version to go back to
            note = (note_t){.why = "it crashed five times in a row", .slot = (uint8_t)update_slot(), .must = ALL};
            strlcpy(note.version, esp_app_get_description()->version, sizeof(note.version));
            if (nvs_flash_init() == ESP_OK) save_note();
            network_restart_panel(); // otherwise the version before would stay without Wi-Fi: network.c counts these starts, too
        }
    }
#if CONFIG_TOKENTANKS_DEBUG
    if (kept.fault_slot == (uint32_t)update_slot() && kept.fault == CRASH_AT_START) abort();
#endif
}

void update_load(void)
{
    note_t saved;
    size_t size = sizeof(saved);
    nvs_handle_t nvs;
    if (nvs_open("panel", NVS_READONLY, &nvs) == ESP_OK) {
        if (nvs_get_blob(nvs, "update", &saved, &size) == ESP_OK && size == sizeof(saved)) note = saved;
        nvs_close(nvs);
    }
    if (on_trial) ESP_ERROR_CHECK(esp_register_shutdown_handler(before_restart)); // not in update_start(): a restart before this line has to end the trial (app_main.c)
    if (on_trial || !note.version[0]) return;
    if (!note.must) { // told before. Since then, a newer version can have come over the cable
        if (strncmp(note.version, esp_app_get_description()->version, 15) <= 0) note.why[0] = '\0';
        return;
    }
    if (note.slot == update_slot()) { // the new version's second start, so it works
        step = DONE;
        note = (note_t){0};
    } else {
        step = FAILED;
        note.must = 0;
        if (!note.why[0] && esp_reset_reason() == ESP_RST_POWERON) strlcpy(note.why, "the panel was switched off too early", sizeof(note.why));
        if (!note.why[0]) snprintf(note.why, sizeof(note.why), "it stopped (%s)", status_last_start());
        ESP_LOGE(TAG, "The update to %s did not work: %s", note.version, note.why);
    }
    save_note();
}

void update_keep(void)
{
    const int64_t now = seconds();
    if (now >= CALM) kept.crashes = 0;
    if (leaving) network_restart_panel();
#if CONFIG_TOKENTANKS_DEBUG
    if (kept.fault_slot == (uint32_t)update_slot()) {
        network_status_t net;
        network_get_status(&net);
        if (!on_trial && kept.fault == CRASH_AFTERWARDS && net.online) abort(); // as if something in the network did it
        while (on_trial && kept.fault == HANG_ON_TRIAL) vTaskDelay(1000);
    }
#endif
    if (on_trial && now >= TRIAL) judge(now);
    bool wanted;
    LOCKED(wanted = step == INSTALLING);
    if (!wanted) return;
    const char *const problem = install();
    if (problem) ESP_LOGE(TAG, "%s", problem);
    else accounts_save_soon(), leaving = true;
    LOCKED(if (problem) step = FAILED, over = seconds(), rejected = problem);
}

// ---- For the page and the screen ----

static int now_doing(int *done) // what is over is news for an hour
{
    int now;
    int64_t since;
    LOCKED(now = step; *done = percent; since = over);
    return (now == DONE || now == FAILED) && seconds() - since > NEWS ? NOTHING : now;
}

void update_get(update_t *out)
{
    *out = (update_t){0};
    const int now = now_doing(&out->percent);
    out->step = (const char *[]){"", "installing", "trying", "done", ""}[now];
    if (now == INSTALLING) strlcpy(out->version, ((const update_head_t *)file)->version, sizeof(out->version));
    if (now == INSTALLING || now == TRYING) return; // meanwhile the keeper can change the note
    LOCKED(if (rejected) strlcpy(out->problem, rejected, sizeof(out->problem)));
    if (!out->problem[0] && note.why[0])
        snprintf(out->problem, sizeof(out->problem), "The update to %s did not work: %s.%s", note.version, note.why,
                 note.slot == update_slot() ? "" : " The panel goes on with the version before."); // hardly ever: that one is broken, too
}

const char *update_news(bool trouble)
{
    static char text[40];
    int done;
    const int now = now_doing(&done);
    drawn_at = (uint32_t)seconds();
    if (now == TRYING) return "Trying the new version";
    if (now == INSTALLING) return snprintf(text, sizeof(text), "Installing an update, %d%%", done), text;
    if (now == NOTHING || trouble) return NULL;
    return now == DONE ? "The new version is installed" : "The update did not work";
}

const char *update_command(const char *line)
{
    if (!strcmp(line, "update")) {
        update_t u;
        update_get(&u);
        printf("@Slot %d%s, step \"%s\", %d%%, crashes %u, problem \"%s\"\n", update_slot(), on_trial ? " on trial" : "", u.step, u.percent, (unsigned)kept.crashes, u.problem);
        for (int i = 0; i < 2; ++i) {
            esp_ota_img_states_t state;
            esp_app_desc_t d;
            const esp_partition_t *const p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_MIN + i, NULL);
            const bool known = esp_ota_get_state_partition(p, &state) == ESP_OK, there = esp_ota_get_partition_description(p, &d) == ESP_OK;
            printf("@Slot %d has %s, state %d\n", i, there ? d.version : "nothing", known ? (int)state : -1);
        }
        return "ok";
    }
    if (strncmp(line, "fault ", 6)) return NULL;
    const char *const what = line + 6;
    kept.fault = !strcmp(what, "crash") ? CRASH_AT_START : !strcmp(what, "hang") ? HANG_ON_TRIAL : !strcmp(what, "later") ? CRASH_AFTERWARDS
        : (uint32_t)atoi(what) & ALL;
    kept.fault_slot = 1 - (uint32_t)update_slot();
    return "ok";
}
