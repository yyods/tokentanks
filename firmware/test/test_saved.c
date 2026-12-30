// Runs on the computer, not on the board: tools\test_firmware.ps1
// What must survive a restart: the accounts with their names and places, the time zone, the night, the PIN and the device key. This is
// the real code with a made-up flash in a file. The program runs itself again and again, and each run is a start of the panel.
#include <process.h>
#include "stub/board.h"

static struct tm *localtime_r(const time_t *t, struct tm *out) // Bangkok
{
    const time_t there = *t + 7 * 3600;
    *out = *gmtime(&there);
    return out;
}
static size_t strlcpy(char *to, const char *from, size_t size) { return (size_t)snprintf(to, size, "%s", from); }
static char rule_in_use[65];
static int setenv(const char *name, const char *value, int unused)
{
    (void)name, (void)unused;
    strlcpy(rule_in_use, value, sizeof(rule_in_use));
    return 0;
}
static esp_err_t esp_vfs_littlefs_unregister(const char *unused) { (void)unused; return ESP_OK; }
static esp_err_t nvs_get_u8(nvs_handle_t nvs, const char *key, uint8_t *out) { return nvs_get_blob(nvs, key, out, &(size_t){1}); }
static esp_err_t nvs_set_u8(nvs_handle_t nvs, const char *key, uint8_t in) { return nvs_set_blob(nvs, key, &in, 1); }
static bool trial;

#include "../main/rules.c"
#include "../main/history.c"
// Both files have things of their own with these names
#define TAG settings_tag
#define mutex settings_mutex
#define sandbox settings_made_up
#define set_aside settings_set_aside
#include "../main/settings.c"
#undef TAG
#undef mutex
#undef sandbox
#undef set_aside
#undef LOCKED
#include "../main/accounts.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

enum { NOW = 1798263000 };
static int64_t running = 5000000;
int64_t esp_timer_get_time(void) { return running; }
int64_t network_time(void) { return NOW + running / 1000000; }
uint32_t esp_random(void) { return (uint32_t)rand() * 40503u; }
bool update_on_trial(void) { return trial; }

// ---- The flash. A power cut loses what was not committed ----

static struct { int count; struct { char key[16]; size_t size; uint8_t data[4000]; } list[14]; } flash;
static char flash_file[300];
static int writes;

static int item(const char *key)
{
    int i = 0;
    while (i < flash.count && strcmp(flash.list[i].key, key)) ++i;
    return i;
}
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *out)
{
    *out = 1;
    return !strcmp(space, "panel") && (flash.count || mode == NVS_READWRITE) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_get_blob(nvs_handle_t nvs, const char *key, void *out, size_t *size)
{
    const int i = item(key);
    if (nvs != 1 || i == flash.count) return ESP_ERR_NVS_NOT_FOUND;
    if (flash.list[i].size > *size) return ESP_ERR_NVS_INVALID_LENGTH;
    *size = flash.list[i].size;
    memcpy(out, flash.list[i].data, *size);
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t nvs, const char *key, const void *in, size_t size)
{
    const int i = item(key);
    CHECK(nvs == 1 && strlen(key) < 16 && size <= sizeof(flash.list[i].data) && i < 14);
    if (i == flash.count) strcpy(flash.list[flash.count++].key, key);
    memcpy(flash.list[i].data, in, flash.list[i].size = size);
    ++writes;
    return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t nvs, const char *key, char *out, size_t *size) { return nvs_get_blob(nvs, key, out, size); }
esp_err_t nvs_set_str(nvs_handle_t nvs, const char *key, const char *in) { return nvs_set_blob(nvs, key, in, strlen(in) + 1); }
void nvs_close(nvs_handle_t nvs) { (void)nvs; }
esp_err_t nvs_commit(nvs_handle_t nvs)
{
    FILE *const f = fopen(flash_file, "wb");
    CHECK(nvs == 1 && f && fwrite(&flash, sizeof(flash), 1, f) == 1 && !fclose(f));
    return ESP_OK;
}

// ---- The panel ----

static void seconds(int n) { while (n--) running += 1000000, settings_save(), accounts_save(); } // as the task "keeper" does

static void start(void)
{
    FILE *const f = fopen(flash_file, "rb");
    if (f) CHECK(fread(&flash, sizeof(flash), 1, f) == 1 && !fclose(f));
    settings_load();
    accounts_load();
}

static void change(int what, provider_t provider, const char *code, const char *name, int place)
{
    change_t c = {.what = what, .provider = provider, .place = place};
    strcpy(c.code, code);
    strcpy(c.name, name);
    CHECK(!accounts_change(&c));
}

static void report(provider_t provider, const char *code, int used, const char *computer)
{
    report_t r = {.provider = provider, .plan = "Ultra", .weekly = {used, NOW + 3 * DAY + code[0] * HOUR}, .banked_resets = -1};
    strcpy(r.code, code);
    snprintf(r.email, sizeof(r.email), "%s@example.com", code);
    strcpy(r.computer, computer);
    CHECK(accounts_report(&r) == TAKEN);
}

#define SECRET_TEXT "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjE=\n-----END OPENSSH PRIVATE KEY-----\n"

static void check_what_was_chosen(void)
{
    accounts_t a;
    settings_t s;
    seen_t c[SEEN];
    accounts_get(&a), settings_get(&s), accounts_computers(c);
    CHECK(settings_found() && found);
    CHECK(a.count == 3 && a.known == 4 && !strcmp(a.list[0].last.code, "d") && !strcmp(a.list[1].last.code, "a") && !strcmp(a.list[2].last.code, "c"));
    CHECK(!strcmp(a.list[3].last.code, "b") && !strcmp(a.list[3].name, "Old") && a.list[3].last.weekly.used == 2000); // removed, with its numbers
    CHECK(!strcmp(a.list[0].name, "Studio") && !strcmp(a.list[1].name, "ที่ทำงาน") && !a.list[2].name[0] && a.list[1].last.weekly.used == 1000);
    CHECK(!strcmp(s.zone, "Europe/Berlin") && !strcmp(s.rule, "CET-1CEST,M3.5.0,M10.5.0/3") && !strcmp(rule_in_use, s.rule));
    CHECK(s.night.from == 42 && s.night.until == 13 && s.night.light == 3);
    CHECK(!strcmp(s.pin, "654321") && !strcmp(s.key, "0123456789abcdef0123456789abcdef"));
    char private[SECRET];
    CHECK(settings_secret(private) && !strcmp(private, SECRET_TEXT));
    CHECK(!strcmp(s.server.host, "ws1.example.net") && !strcmp(s.server.user, "me") && s.server.port == 2222);
    CHECK(!strcmp(s.server.local, "10.1.2.3") && s.server.local_port == 22 && !strcmp(s.server.key, "AAAA"));
    CHECK(!strcmp(c[0].name, "mini PC") && !strcmp(c[1].name, "laptop") && !c[2].name[0] && c[0].at == NOW + 9);
}

static void first_start(void)
{
    settings_t s;
    start();
    CHECK(!writes && !settings_found() && !found); // a new version on trial saves nothing, not even what it could not find
    seconds(1);
    CHECK(settings_found());
    settings_get(&s);
    CHECK(strlen(s.pin) == 6 && strspn(s.pin, "0123456789") == 6 && strlen(s.key) == 32 && strspn(s.key, "0123456789abcdef") == 32);
    CHECK(!strcmp(s.zone, "Etc/UTC") && !strcmp(rule_in_use, "UTC0") && writes >= 2);
    CHECK(s.night.from == 46 && s.night.until == 14 && s.night.light == 6);
    char key[65];
    strcpy(key, s.key);
    settings_new_key();
    settings_get(&s);
    CHECK(strcmp(key, s.key) && strlen(s.key) == 32);
    strcpy(settings.pin, "654321"), strcpy(settings.key, "0123456789abcdef0123456789abcdef");
    settings_set_zone("Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3");
    settings_set_night((night_t){42, 13, 3});
    char private[SECRET];
    CHECK(!s.server.host[0] && !settings_secret(private));
    settings_set_secret(SECRET_TEXT);
    settings_set_server(&(whereabouts_t){"ws1.example.net", "me", "10.1.2.3", "AAAA", 2222, 22});
    seconds(2);
    report(CLAUDE, "a", 1000, "laptop"), report(CLAUDE, "b", 2000, "laptop"), report(CLAUDE, "c", 3000, "laptop");
    seconds(1);
    report(OPENAI, "d", 4000, "mini PC");
    change(RENAME, CLAUDE, "a", "ที่ทำงาน", 0), change(RENAME, OPENAI, "d", "Studio", 0), change(RENAME, CLAUDE, "b", "Old", 0);
    change(PLACE, OPENAI, "d", "", 0), change(PLACE, CLAUDE, "b", "", PLACES);
    seconds(1); // the owner's changes do not wait for the minute
}

static void second_start(void)
{
    start();
    check_what_was_chosen();
    writes = 0;
    seconds(300);
    CHECK(!writes); // the flash is written only when something is new
    CHECK(!strcmp(accounts_command("sandbox 1798263000"), "ok"));
    report(CLAUDE, "xa", 5000, "test");
    change(RENAME, CLAUDE, "xa", "Made up", 0);
    settings_t s;
    settings_get(&s);
    CHECK(s.night.from == 46 && s.night.light == 6); // the tests know when it gets dim
    char private[SECRET];
    CHECK(!s.server.host[0] && !settings_secret(private)); // they never call the owner's server, nor with the panel's key
    settings_set_server(&(whereabouts_t){"test", "x", "", "", 1, 0}), settings_set_secret("made up");
    settings_set_zone("Asia/Tokyo", "JST-9"), settings_new_key(), settings_set_night((night_t){1, 2, 9});
    seconds(100);
    settings_get(&s);
    CHECK(!strcmp(s.pin, "123456") && strcmp(s.key, "0123456789abcdef0123456789abcdef") && !writes); // a test saves nothing
}

static void third_start(void) // in the middle of the test
{
    start();
    check_what_was_chosen();
    writes = 0, settings_set_night((night_t){AS_BEFORE, AS_BEFORE, 4}), seconds(1);
    CHECK(writes == 1); // a power cut meanwhile can cost only what is being written
    writes = 0, settings_set_zone("Asia/Tokyo", "JST-9"), seconds(1);
    CHECK(writes == 1);
    settings_set_zone("Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"), settings_set_night((night_t){42, 13, 3}), seconds(1);
}

static void odd_server(void) // the same
{
    settings_t s;
    start();
    settings_get(&s);
    const whereabouts_t good = s.server;
    settings_set_server(&(whereabouts_t){0}), seconds(1); // the owner has taken it away
    char private[SECRET], long_one[SECRET + 1];
    settings.server = good, settings_load(), settings_get(&s);
    CHECK(!s.server.host[0] && settings_secret(private) && !strcmp(private, SECRET_TEXT));
    for (int size = SECRET; size <= SECRET + 1; ++size) { // one more letter than there is room for
        memset(long_one, 'x', sizeof(long_one)), long_one[size - 1] = '\0';
        memset(&settings.server, 0, sizeof(settings.server));
        nvs_set_blob(1, "server", &good, sizeof(good) - 1), nvs_set_str(1, "secret", long_one), nvs_commit(1);
        settings_load(), settings_get(&s);
        CHECK(!s.server.host[0] && settings_secret(private) == (size == SECRET));
    }
    nvs_set_blob(1, "server", &good, sizeof(good)), nvs_set_str(1, "secret", SECRET_TEXT), nvs_commit(1);
}

static void odd_night(void) // from another version, or damaged
{
    static const struct { size_t size; uint8_t data[4]; } odd[] = {{3, {48, 13, 3}}, {3, {42, 13, 0}}, {3, {42, 13, 11}}, {2, {42, 13}}, {4, {42, 13, 3, 1}}};
    settings_t s;
    start();
    for (int i = 0; i < 5; ++i) {
        nvs_set_blob(1, "night", odd[i].data, odd[i].size), nvs_commit(1);
        settings.night = (night_t)FIRST_NIGHT;
        settings_load(), settings_get(&s);
        CHECK(s.night.from == 46 && s.night.until == 14 && s.night.light == 6);
    }
    nvs_set_blob(1, "night", (uint8_t[]){42, 13, 3}, 3), nvs_commit(1);
}

static void without_numbers(void) // when the power fails while they are being saved, they can be gone
{
    FILE *const f = fopen(flash_file, "rb");
    CHECK(f && fread(&flash, sizeof(flash), 1, f) == 1 && !fclose(f));
    flash.list[item(SAVED)] = flash.list[flash.count - 1], --flash.count;
    nvs_commit(1);
    accounts_t a;
    start();
    accounts_get(&a);
    CHECK(a.count == 3 && a.known == 4 && !strcmp(a.list[0].last.code, "d") && !strcmp(a.list[0].name, "Studio") && !strcmp(a.list[1].name, "ที่ทำงาน"));
    CHECK(!strcmp(a.list[3].name, "Old") && !a.list[0].last.weekly.resets_at && a.list[0].last.provider == OPENAI && a.list[1].letter == 'A');
}

// At first, the panel saved four accounts at most, without names
static void old_panel(void)
{
    struct { int count; struct { report_t last; int64_t reported_at; bool not_started; char letter; } list[4]; } old = {.count = 2};
    _Static_assert(sizeof(old) == 872 && offsetof(__typeof__(old.list[0]), letter) == offsetof(account_t, letter), "not what was saved then");
    for (int i = 0; i < 2; ++i) {
        old.list[i].last = (report_t){.provider = i ? OPENAI : CLAUDE, .code = {(char)('p' + i)}, .weekly = {1500, NOW + DAY}, .banked_resets = -1};
        old.list[i].reported_at = NOW - 60, old.list[i].letter = 'A';
    }
    nvs_set_blob(1, "accounts", &old, sizeof(old));
    nvs_commit(1);
}

static void update(void)
{
    accounts_t a;
    start();
    accounts_get(&a);
    CHECK(a.count == 2 && a.known == 2 && !strcmp(a.list[0].last.code, "p") && a.list[1].last.provider == OPENAI && a.list[1].last.weekly.used == 1500);
    CHECK(!a.list[0].name[0] && a.list[0].letter == 'A' && a.list[0].reported_at == NOW - 60);
    change(RENAME, CLAUDE, "p", "New", 0);
    report(CLAUDE, "r", 1600, "laptop");
    seconds(1);
    writes = 0;
    report(CLAUDE, "r", 1700, "laptop");
    seconds(20);
    CHECK(!writes); // a number waits for up to a minute
    accounts_save_soon();
    seconds(1);
    CHECK(writes); // but not when the panel is about to start again
}

static void after_update(void)
{
    accounts_t a;
    start();
    accounts_get(&a);
    CHECK(a.count == 3 && !strcmp(a.list[0].name, "New") && a.list[0].last.weekly.used == 1500 && a.list[1].last.weekly.used == 1700);
    CHECK(flash.list[item("accounts")].size == 872); // an older version that is started again still finds its own
}

static void odd_readings(void) // the file system with them cannot be opened
{
    start();
    trial = true, writes = 0;
    mount_history_at_start();
    CHECK(!formats && !writes); // it never could, as on a new panel. But a version on trial changes nothing
    trial = false, nvs_set_u8(1, "history_missed", 0);
    for (int i = 0; i < 2; ++i) mount_history_at_start();
    trial = true, writes = 0;
    for (int i = 0; i < 3; ++i) mount_history_at_start();
    CHECK(!formats && !writes);
    trial = false, mount_history_at_start();
    CHECK(formats == 1); // the third start in a row without a trial
}

int main(int argc, char **argv)
{
    static void (*const starts[])(void) = {first_start, second_start, third_start, odd_server, odd_night, without_numbers, old_panel, update, after_update, odd_readings};
    if (argc > 1) {
        const int step = argv[1][0] - '0';
        snprintf(flash_file, sizeof(flash_file), "%s.%d", argv[0], step / 6);
        srand((unsigned)time(NULL));
        starts[step]();
        return failures != 0;
    }
    for (int i = 0; i < 2; ++i) snprintf(flash_file, sizeof(flash_file), "%s.%d", argv[0], i), remove(flash_file);
    for (int i = 0; i < (int)(sizeof(starts) / sizeof(*starts)) && !failures; ++i) {
        failures = (int)_spawnl(_P_WAIT, argv[0], argv[0], (char[]){(char)('0' + i), 0}, NULL);
        if (failures) printf("start %d: result %d\n", i, failures);
    }
    printf(failures ? "saved settings: FAILED\n" : "saved settings: all right\n");
    return failures != 0;
}
