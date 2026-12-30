#include "accounts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "network.h"
#include "nvs.h"
#include "settings.h"
#include "update.h"

static const char *TAG = "accounts";

static SemaphoreHandle_t mutex; // guards everything below
static accounts_t accounts;
static history_t *history;      // their readings
static unsigned changes;
static bool unsaved;            // also while they are being saved
static bool found;              // there are some in flash, and this version can read them
static int64_t saved_at;
static unsigned counted[LATER + 1]; // results since the start
static char last_misfit[80];
static seen_t computers[SEEN];
static login_t logins[LOGINS];  // never in flash: the server says it again, once a minute

static bool sandbox;            // debug: these are made-up accounts
static accounts_t set_aside;    // the real ones
static seen_t real_computers[SEEN];
static history_t *real_history; // and their readings. Without a sandbox, the same as history
static int64_t shift;           // from the real time to that of the sandbox
static int64_t sandbox_until;   // when a test program was killed, the panel must find back by itself

#define LOCKED(...) do { xSemaphoreTake(mutex, portMAX_DELAY); __VA_ARGS__; xSemaphoreGive(mutex); } while (0)

int64_t panel_time(void)
{
    const int64_t now = network_time();
    return now ? now + shift : 0;
}

// ---- Flash ----

// Any change to accounts_t, or to what it is made of, needs a new key ("accounts3") and code that converts what is
// saved under the old one. An older version that is started again (M-5) then still finds its own.
static const char SAVED[] = "accounts2", BEFORE_NAMES[] = "accounts", CHOSEN[] = "chosen";
_Static_assert(sizeof(account_t) == 256, "account_t has changed, see above");

// What the owner has chosen has a key of its own, which is written only when it changes. The other one is written every
// minute, and this version of ESP-IDF can lose a key when the power fails in the middle of that.
typedef struct {
    int count, known;
    struct { provider_t provider; char code[17], letter, name[sizeof(((account_t *)0)->name)]; } list[KNOWN];
} chosen_t;
static chosen_t chosen; // as it is in flash

static size_t size_of(int known) { return offsetof(accounts_t, list) + (size_t)known * sizeof(account_t); }

static void load_numbers(nvs_handle_t nvs)
{
    size_t size = sizeof(accounts);
    esp_err_t err = nvs_get_blob(nvs, SAVED, &accounts, &size);
    if (err == ESP_OK && (unsigned)accounts.known <= KNOWN && size == size_of(accounts.known) && (unsigned)accounts.count <= PLACES
        && accounts.count <= accounts.known) return;
    accounts = (accounts_t){0};
    if (err != ESP_ERR_NVS_NOT_FOUND) ESP_LOGE(TAG, "The saved accounts cannot be read (%s, %u bytes)", esp_err_to_name(err), (unsigned)size);

    // Four accounts at most, and each the same as now up to its name
    struct { int count, unused; struct { char same[offsetof(account_t, name)], rest[216 - offsetof(account_t, name)]; } list[PLACES]; } old;
    size = sizeof(old);
    err = nvs_get_blob(nvs, BEFORE_NAMES, &old, &size);
    if (err != ESP_OK || size != sizeof(old) || (unsigned)old.count > PLACES) return;
    accounts.count = accounts.known = old.count;
    for (int i = 0; i < old.count; ++i) memcpy(&accounts.list[i], old.list[i].same, sizeof(old.list[i].same));
}

static void load_chosen(nvs_handle_t nvs)
{
    size_t size = sizeof(chosen);
    if (nvs_get_blob(nvs, CHOSEN, &chosen, &size) != ESP_OK || size != sizeof(chosen) || (unsigned)chosen.count > PLACES
        || (unsigned)chosen.known > KNOWN || chosen.count > chosen.known) {
        chosen = (chosen_t){0};
        return;
    }
    const accounts_t numbers = accounts;
    accounts = (accounts_t){.count = chosen.count, .known = chosen.known};
    for (int i = 0; i < chosen.known; ++i) {
        const account_t *const a = find_account(&numbers, chosen.list[i].provider, chosen.list[i].code);
        account_t *const now = &accounts.list[i];
        if (a) *now = *a;
        else now->last.provider = chosen.list[i].provider, strcpy(now->last.code, chosen.list[i].code), now->last.banked_resets = -1;
        now->letter = chosen.list[i].letter;
        strcpy(now->name, chosen.list[i].name);
    }
}

void accounts_load(void)
{
    mutex = xSemaphoreCreateMutex();
    history = real_history = heap_caps_calloc(1, sizeof(*history), MALLOC_CAP_SPIRAM);
    assert(mutex && history);
    nvs_handle_t nvs;
    if (nvs_open("panel", NVS_READONLY, &nvs) == ESP_OK) {
        load_numbers(nvs);
        load_chosen(nvs);
        nvs_close(nvs);
    }
    recall_computers(computers, &accounts);
    found = accounts.known;
    ESP_LOGI(TAG, "%d accounts from before, and %d that were removed", accounts.count, accounts.known - accounts.count);
}

static void leave_sandbox(void) // with the mutex held
{
    if (sandbox) {
        accounts = set_aside;
        memcpy(computers, real_computers, sizeof(computers));
        free(history);
        history = real_history;
        sandbox = false;
        settings_sandbox(false);
        shift = 0;
        ++changes;
    }
    unsaved = true;
    saved_at = 0; // so they are saved at once
}

static void choose(chosen_t *out, const accounts_t *all)
{
    memset(out, 0, sizeof(*out)); // all of it, so that two of them can be compared
    out->count = all->count, out->known = all->known;
    for (int i = 0; i < all->known; ++i) {
        out->list[i].provider = all->list[i].last.provider;
        out->list[i].letter = all->list[i].letter;
        strcpy(out->list[i].code, all->list[i].last.code);
        strcpy(out->list[i].name, all->list[i].name);
    }
}

void accounts_save(void)
{
    static accounts_t copy; // only one task saves
    static chosen_t now_chosen;
    static int64_t again;
    const int64_t now = esp_timer_get_time();
    bool save;
    unsigned version;
    LOCKED(if (sandbox && now > sandbox_until) leave_sandbox());
    if (now < again) return;
    // What the owner has changed at once, and the numbers once a minute at most. The flash can be written about 14 years
    // like that, day and night.
    LOCKED(copy = accounts;
           version = changes;
           choose(&now_chosen, &copy);
           save = unsaved && !sandbox && (!saved_at || now - saved_at >= 60000000 || memcmp(&now_chosen, &chosen, sizeof(chosen)));
           if (save) saved_at = now);
    if (!save) return;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("panel", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        if (memcmp(&now_chosen, &chosen, sizeof(chosen))) err = nvs_set_blob(nvs, CHOSEN, &now_chosen, sizeof(now_chosen));
        if (err == ESP_OK) chosen = now_chosen, err = nvs_set_blob(nvs, SAVED, &copy, size_of(copy.known));
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "The accounts could not be saved: %s", esp_err_to_name(err));
        again = now + 60000000;
    } else LOCKED(if (changes == version) unsaved = false; found = true);
}

void accounts_save_soon(void) { LOCKED(saved_at = 0); }

// ---- Readings: a file for each account and week, in a partition of their own ----

static const char FOLDER[] = "/history", PARTITION[] = "history";
static bool mounted;

static bool mount_history(bool may_format)
{
    const esp_vfs_littlefs_conf_t files = {.base_path = FOLDER, .partition_label = PARTITION, .format_if_mount_failed = may_format};
    if (mounted) esp_vfs_littlefs_unregister(PARTITION);
    mounted = esp_vfs_littlefs_register(&files) == ESP_OK;
    return mounted;
}

// The file system would begin anew after any error, even after a single failed read, and all readings would be gone. So it
// may do that only if it was never mounted before, or at the third start in a row that cannot mount it. And never on trial.
static void mount_history_at_start(void)
{
    static const char MISSED[] = "history_missed"; // so many starts in a row
    nvs_handle_t nvs;
    uint8_t before = 0;
    const bool open = nvs_open("panel", NVS_READWRITE, &nvs) == ESP_OK;
    const bool never = open && nvs_get_u8(nvs, MISSED, &before) == ESP_ERR_NVS_NOT_FOUND;
    for (int i = 0; i < 3 && !mount_history(false); ++i) vTaskDelay(pdMS_TO_TICKS(300));
    if (!mounted && (never || before >= 2) && !update_on_trial()) mount_history(true);
    const uint8_t missed = mounted ? 0 : before + 1;
    if (open && (never ? mounted : missed != before) && !update_on_trial()) {
        nvs_set_u8(nvs, MISSED, missed);
        nvs_commit(nvs);
    }
    if (open) nvs_close(nvs);
}

void accounts_load_history(void)
{
    const int64_t start = esp_timer_get_time();
    mount_history_at_start();
    if (!mounted) {
        ESP_LOGE(TAG, "The readings cannot be used"); // everything else works without them
        return;
    }
    static accounts_t copy;
    accounts_get(&copy);
    history_t *const loaded = heap_caps_calloc(1, sizeof(*loaded), MALLOC_CAP_SPIRAM), *before = real_history;
    if (!loaded) return;
    for (int i = 0; i < 2; ++i) { // without the mutex, because the screen must not wait for flash
        memset(loaded, 0, sizeof(*loaded));
        if (load_history(loaded, &copy, FOLDER) || !mount_history(false)) break;
        ESP_LOGE(TAG, "The readings could not be read");
    }
    int count = 0;
    for (int i = 0; i < KNOWN; ++i) count += loaded->weeks[i].count;
    LOCKED(real_history = loaded; if (!sandbox) history = loaded);
    free(before);
    ESP_LOGI(TAG, "%d readings from before, after %d ms", count, (int)((esp_timer_get_time() - start) / 1000));
}

void accounts_save_history(void)
{
    static page_t page; // only one task saves
    static int64_t tidied, again;
    const int64_t running = esp_timer_get_time(), now = network_time();
    if (running < again) return;
    bool good = mounted;
    for (int i = 0; good && i < KNOWN; ++i) {
        bool more;
        LOCKED(more = take_page(&real_history->weeks[i], &page));
        if (!more) continue;
        const int64_t start = esp_timer_get_time();
        good = write_page(FOLDER, &page);
        if (!good) break;
        ESP_LOGI(TAG, "%d readings of %s saved in %d ms", page.count, page.code, (int)((esp_timer_get_time() - start) / 1000));
        LOCKED(mark_page(real_history, &page));
    }
    if (good && now && now - tidied >= DAY) {
        const int removed = tidy_history(FOLDER, now);
        good = removed >= 0;
        if (good) tidied = now;
        if (removed > 0) ESP_LOGI(TAG, "%d weeks removed that ended more than 30 days ago", removed);
    }
    if (good) return;
    ESP_LOGE(TAG, "The readings could not be saved"); // they stay in memory until then
    again = running + 10LL * MINUTE * 1000000;
    mount_history(false);
}

// ---- Reports ----

result_t accounts_report(const report_t *r)
{
    static const char *const results[] = {
        [TAKEN] = "taken", [OLD] = "of an earlier week", [MISFIT] = "of another account", [FULL] = "no place left", [LATER] = "not now",
    };
    if (r->test) {
        LOCKED(see_computer(computers, r->computer, panel_time()));
        ESP_LOGI(TAG, "A test report from %s", r->computer);
        return TAKEN;
    }
    result_t result = LATER;
    LOCKED(if (sandbox == (r->code[0] == 'x')) {
               see_computer(computers, r->computer, panel_time());
               const account_t *a = find_account(&accounts, r->provider, r->code);
               const int64_t known_at = a ? a->reported_at : 0;
               result = take_report(&accounts, r, panel_time());
               if (result == TAKEN) add_reading(history, &accounts, r, known_at);
           }
           ++counted[result];
           if (result == TAKEN) ++changes, unsaved = true;
           if (result == MISFIT) snprintf(last_misfit, sizeof(last_misfit), "%s from %s", r->code, r->computer));
    ESP_LOGI(TAG, "%s %s from %s, %d.%02d%% used%s: %s", r->provider == CLAUDE ? "Claude" : "OpenAI", r->code, r->computer,
             r->weekly.used / 100, r->weekly.used % 100, r->live ? ", live" : "", results[result]);
    return result;
}

bool accounts_found(void) { return found && mounted; }
bool accounts_sandbox(void) { return sandbox; }

unsigned accounts_get(accounts_t *out)
{
    unsigned number;
    LOCKED(*out = accounts; number = changes);
    return number;
}

void accounts_week(const account_t *a, week_t *out) { LOCKED(copy_week(history, a, out)); }

void accounts_computers(seen_t out[SEEN]) { LOCKED(memcpy(out, computers, sizeof(computers))); }

void accounts_logins(const login_t list[LOGINS])
{
    LOCKED(if (list) memcpy(logins, list, sizeof(logins)); else memset(logins, 0, sizeof(logins)));
}

int64_t accounts_until(const account_t *a)
{
    int64_t until = 0;
    if (a->last.provider == CLAUDE) LOCKED(for (int i = 0; i < LOGINS; ++i) if (!strcmp(logins[i].code, a->last.code)) until = logins[i].until);
    return until;
}

const char *accounts_change(const change_t *c)
{
    const char *problem = NULL;
    LOCKED(account_t *const a = find_account(&accounts, c->provider, c->code);
           if (!a) problem = "The panel does not know this account any more.";
           else if (c->what == RENAME && !name_account(a, c->name)) problem = "A name has up to 12 letters, digits or signs. The panel has no emoji.";
           else if (c->what == PLACE && !place_account(&accounts, a, c->place)) problem = "The panel is full. Remove an account first.";
           else if (c->what == CLEAR) clear_week(&accounts, c->code), clear_readings(history, c->code), saved_at = 0; // or a power cut brings it back
           if (!problem) ++changes, unsaved = true);
    return problem;
}

// ---- Debug ----

static void print_accounts(void)
{
    static accounts_t all;
    accounts_get(&all);
    const int64_t now = panel_time();
    for (int i = 0; i < all.known; ++i) {
        const report_t *r = &all.list[i].last;
        const int64_t until = accounts_until(&all.list[i]);
        const tank_t t = tank_of(&all.list[i], now, false, until);
        const week_t *w;
        int count = 0, saved = 0;
        LOCKED(w = week_of(history, &all.list[i]); if (w) count = w->count, saved = w->saved);
        char fable[40] = "", banked[40] = "", readings[48] = "", name[sizeof(all.list[i].name) + 16] = "", login[64] = "", day[16];
        if (r->fable.resets_at) snprintf(fable, sizeof(fable), "; Fable %d.%02d%% used", r->fable.used / 100, r->fable.used % 100);
        if (r->banked_resets >= 0) snprintf(banked, sizeof(banked), "; %d banked resets", r->banked_resets);
        if (w) snprintf(readings, sizeof(readings), "; %d readings, %d in flash", count, saved);
        if (all.list[i].name[0]) snprintf(name, sizeof(name), "; named %s", all.list[i].name);
        tell_date(day, sizeof(day), safe_day(until));
        if (until) snprintf(login, sizeof(login), "; its login on the server lasts until %s", day);
        // In one piece. Otherwise the log message of another task can land in the middle
        printf("@%s %c  %s  %d.%02d%% used, %s %s, line %d, %s %s; from %s at %lld%s%s%s%s%s%s\n", r->provider == CLAUDE ? "Claude" : "OpenAI",
               all.list[i].letter, r->code, r->weekly.used / 100, r->weekly.used % 100,
               t.number, (const char *[]){"empty", "blue", "amber", "red", "gray"}[t.look], t.line, t.first, t.second, r->computer,
               (long long)all.list[i].reported_at, fable, banked, readings, name, login, i < all.count ? "" : "; REMOVED");
    }
    printf("@Reports since the start: %u taken, %u of an earlier week, %u of another account, %u without a place. %s%s\n", counted[TAKEN],
           counted[OLD], counted[MISFIT], counted[FULL], sandbox ? "SANDBOX: these are not the real accounts. " : "",
           unsaved ? "Not saved yet" : "All saved");
    if (counted[MISFIT]) printf("@The last one of another account was sent as %s\n", last_misfit);
}

const char *accounts_command(const char *line)
{
    const char *answer = "ok";
    if (!strcmp(line, "accounts")) print_accounts();
    else if (!strncmp(line, "clear ", 6)) {
        LOCKED(if (!clear_week(&accounts, line + 6)) answer = "error there is no such account";
               else clear_readings(history, line + 6), ++changes, unsaved = true, saved_at = 0); // or a power cut brings it back
    } else if (!strcmp(line, "sandbox off")) {
        LOCKED(leave_sandbox());
    } else if (!strncmp(line, "sandbox ", 8)) {
        const int64_t at = atoll(line + 8);
        history_t *made_up = heap_caps_calloc(1, sizeof(*made_up), MALLOC_CAP_SPIRAM);
        if (!made_up) return "error no memory";
        LOCKED(if (!sandbox) {
                   set_aside = accounts, accounts = (accounts_t){0}, unsaved = false, history = made_up, made_up = NULL;
                   memcpy(real_computers, computers, sizeof(computers)), memset(computers, 0, sizeof(computers));
               }
               sandbox = true; settings_sandbox(true); shift = at - time(NULL); ++changes;
               sandbox_until = esp_timer_get_time() + 10LL * MINUTE * 1000000);
        free(made_up); // it was a sandbox already
    } else return NULL;
    return answer;
}
