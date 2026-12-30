// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <direct.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static struct tm *localtime_r(const time_t *t, struct tm *out) { *out = *gmtime(t); return out; }
#include "../main/rules.c"
#include "../main/history.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

static const int64_t THU_22 = 1798729200; // Thursday 31 December 2026, 22:00 in Bangkok
#define START (THU_22 - WEEK)

static accounts_t panel;
static history_t h;
static char folder[300];

static report_t usage(provider_t provider, const char *code, double used, int64_t resets_at, const char *computer)
{
    report_t r = {.provider = provider, .weekly = {(int)(used * 100 + 0.5), resets_at}, .banked_resets = -1, .live = true};
    strcpy(r.code, code);
    strcpy(r.computer, computer);
    return r;
}

static result_t take(report_t r, int64_t now) // as in accounts.c
{
    const account_t *const before = find_account(&panel, r.provider, r.code);
    const int64_t known_at = before ? before->reported_at : 0;
    const result_t result = take_report(&panel, &r, now);
    if (result == TAKEN) add_reading(&h, &panel, &r, known_at);
    return result;
}

static result_t claude(const char *code, double used, const char *computer, int64_t now) { return take(usage(CLAUDE, code, used, THU_22, computer), now); }

static const week_t *week(provider_t provider, const char *code) { return week_of(&h, find_account(&panel, provider, code)); }

static bool has(const week_t *w, int i, int64_t at, int used, const char *computer)
{
    if (w && i < w->count && w->list[i].at == at && w->list[i].used == used && !strcmp(w->computers[w->list[i].computer], computer)) return true;
    if (w && i < w->count) printf("reading %d is %lld %d \"%s\"\n", i, (long long)w->list[i].at - START, w->list[i].used, w->computers[w->list[i].computer]);
    return false;
}

static int files(void)
{
    int n = 0;
    DIR *const d = opendir(folder);
    for (const struct dirent *e; (e = readdir(d));) n += e->d_name[0] != '.';
    closedir(d);
    return n;
}

static void empty_folder(void)
{
    for (char path[600] = "x"; path[0];) {
        path[0] = '\0';
        DIR *const d = opendir(folder);
        for (const struct dirent *e; (e = readdir(d));) if (e->d_name[0] != '.') snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
        closedir(d);
        if (path[0]) remove(path);
    }
}

static void begin(void) { panel = (accounts_t){0}; h = (history_t){0}; empty_folder(); }

static void save(void) // as the keeper does it
{
    for (int i = 0; i < KNOWN; ++i)
        for (page_t page; take_page(&h.weeks[i], &page);) {
            CHECK(write_page(folder, &page));
            mark_page(&h, &page);
        }
}

static void put(const char *name, const char *text)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    FILE *const f = fopen(path, "ab");
    fputs(text, f);
    fclose(f);
}

static void test_which_readings(void) // D-7
{
    begin();
    CHECK(claude("a", 10, "laptop", START - HOUR) == TAKEN && panel.count == 1); // its week is far in the future
    begin();
    const int64_t t = START + 3 * DAY;
    CHECK(claude("a", 10, "laptop", t) == TAKEN);
    const week_t *w = week(CLAUDE, "a");
    CHECK(w && w->count == 1 && has(w, 0, t, 1000, "")); // used before the panel knew the account: nobody knows where
    claude("a", 10, "laptop", t + 60);
    CHECK(w->count == 1);                                // the same ten minutes, nothing used
    claude("a", 10.4, "laptop", t + 120);
    CHECK(w->count == 1);                                // the tank still shows the same number
    claude("a", 10.5, "mini PC", t + 180);
    CHECK(w->count == 2 && has(w, 1, t + 180, 1050, "mini PC"));
    claude("a", 12, "laptop", t + 240);
    CHECK(w->count == 3 && has(w, 2, t + 240, 1200, "laptop")); // both within ten minutes
    claude("a", 5, "mini PC", t + 300);
    CHECK(w->count == 4 && has(w, 3, t + 300, 500, "mini PC")); // reset early (D-2)
    const int64_t slot = (t / 600 + 1) * 600;
    claude("a", 5, "laptop", slot);
    CHECK(w->count == 5 && has(w, 4, slot, 500, "laptop"));
    claude("a", 5, "laptop", slot + 599);
    CHECK(w->count == 5);
    claude("a", 5, "laptop", slot + 600);
    CHECK(w->count == 6);
    claude("a", 7, "laptop", slot + 540); // the clock was corrected: time never runs backwards in the list
    CHECK(w->count == 7 && has(w, 6, slot + 600, 700, "laptop"));

    // A number that does not count leaves no trace, but it is a report of these ten minutes
    report_t idle = usage(CLAUDE, "a", 1, THU_22, "workstation 1");
    idle.live = false;
    take(idle, slot + 1200);
    CHECK(w->count == 8 && has(w, 7, slot + 1200, 700, "workstation 1"));
    CHECK(take(usage(CLAUDE, "a", 99, THU_22 - WEEK, "laptop"), slot + 1800) == OLD && w->count == 8);

    report_t live = usage(CLAUDE, "a", 8, THU_22, "laptop"); // only /usage has Fable's limit
    live.fable = (limit_t){1800, THU_22};
    take(live, slot + 1800);
    take(live, slot + 1860);
    claude("a", 9, "laptop", slot + 1920);
    CHECK(w->fable_at == slot + 1860);
}

static void test_new_week(void)
{
    begin();
    claude("a", 40, "laptop", THU_22 - HOUR);
    CHECK(take(usage(CLAUDE, "a", 2, THU_22 + WEEK, "mini PC"), THU_22 + 20 * MINUTE) == TAKEN);
    const week_t *w = week(CLAUDE, "a");
    CHECK(w && w->count == 1 && has(w, 0, THU_22 + 20 * MINUTE, 200, "mini PC")); // the panel saw the old week end, so these 2% are its own
    take(usage(CLAUDE, "a", 3, THU_22 + WEEK + 4, "mini PC"), THU_22 + 30 * MINUTE); // reset times differ by seconds
    CHECK(w->count == 2);
    // The panel was off for a while, but it knew the account before
    take(usage(CLAUDE, "a", 30, THU_22 + 2 * WEEK, "laptop"), THU_22 + WEEK + 2 * DAY);
    CHECK(week(CLAUDE, "a") == w && w->count == 1 && has(w, 0, THU_22 + WEEK + 2 * DAY, 3000, "laptop"));
    CHECK(!w->computers[2][0]); // the names begin again too

    begin(); // OpenAI's week starts at the first use
    const int64_t t = START + 5 * HOUR + 7;
    take(usage(OPENAI, "o", 0, t + WEEK, "laptop"), t);
    CHECK(!week(OPENAI, "o"));
    take(usage(OPENAI, "o", 0, t + 600 + WEEK, "laptop"), t + 600);
    CHECK(!week(OPENAI, "o"));
    take(usage(OPENAI, "o", 1, t + 900 + WEEK, "laptop"), t + 1200);
    w = week(OPENAI, "o");
    CHECK(w && w->count == 1 && has(w, 0, t + 1200, 100, "laptop"));
    take(usage(OPENAI, "o", 2, t + 901 + WEEK, "laptop"), t + 1800); // the newest time counts, and can differ by a second
    CHECK(week(OPENAI, "o") == w && w->count == 2);
    take(usage(OPENAI, "o", 0, t + DAY + WEEK, "laptop"), t + DAY); // a banked reset was used
    CHECK(!week(OPENAI, "o") && w->count == 0);
    take(usage(OPENAI, "o", 4, t + 2 * DAY + WEEK, "laptop"), t + 2 * DAY + HOUR);
    CHECK(week(OPENAI, "o") && w->count == 1 && has(w, 0, t + 2 * DAY + HOUR, 400, "laptop"));
    take(usage(OPENAI, "o", 7, t + 10 * DAY + WEEK, "laptop"), t + 10 * DAY + HOUR); // no report between two of its weeks
    CHECK(week(OPENAI, "o") == w && w->count == 1 && has(w, 0, t + 10 * DAY + HOUR, 700, "laptop"));
}

static void test_wrong_name(void) // D-8
{
    begin();
    const int64_t t = START + DAY, others = THU_22 - 3 * DAY;
    report_t r = usage(CLAUDE, "a", 90, others - WEEK, "laptop");
    r.live = false;
    take(r, START - 4 * DAY);
    strcpy(r.code, "b"), r.weekly.resets_at = others;
    CHECK(take(r, t) == TAKEN);
    r = usage(CLAUDE, "a", 40, THU_22, "mini PC");
    r.live = false;
    CHECK(take(r, t + 60) == TAKEN);
    const week_t *const w = week(CLAUDE, "a");
    CHECK(w && w->count == 1 && has(w, 0, t + 60, 4000, "")); // the panel never saw this account's own week before
}

static void test_copy(void) // for the details
{
    static week_t copy;
    begin();
    const int64_t t = START + DAY;
    claude("a", 10, "laptop", t);
    claude("a", 10.3, "mini PC", t + 60); // no reading of its own
    const account_t *const a = find_account(&panel, CLAUDE, "a");
    copy_week(&h, a, &copy);
    CHECK(copy.count == 2 && has(&copy, 0, t, 1000, "") && has(&copy, 1, t + 60, 1030, "mini PC") && week(CLAUDE, "a")->count == 1);
    // After a power cut, the readings can know more than the account
    const accounts_t saved = panel;
    claude("a", 15, "laptop", t + 90);
    panel = saved;
    copy_week(&h, a, &copy);
    CHECK(copy.count == 3 && has(&copy, 1, t + 90, 1500, "laptop") && has(&copy, 2, t + 90, 1030, "mini PC"));
    // There are only readings of the week before, or none at all
    const int64_t next = THU_22 + DAY;
    report_t r = usage(CLAUDE, "a", 3, THU_22 + WEEK, "laptop");
    take_report(&panel, &r, next);
    copy_week(&h, a, &copy);
    CHECK(copy.count == 1 && has(&copy, 0, next, 300, ""));
    h = (history_t){0};
    copy_week(&h, a, &copy);
    CHECK(copy.count == 1 && has(&copy, 0, next, 300, ""));
}

static void test_files(void)
{
    begin();
    const int64_t t = START + DAY;
    for (int i = 0; i < 40; ++i) claude("a81f36", 10 + i, i % 3 ? "laptop" : "Anna's MacBook Pro, 16 inches...", t + i * 600);
    take(usage(OPENAI, "o", 5, t + 3 * DAY, "laptop"), t);
    save();
    CHECK(files() == 2);
    for (int i = 40; i < 50; ++i) claude("a81f36", 10 + i, "mini PC", t + i * 600);
    save();
    save();
    CHECK(files() == 2);

    static history_t before;
    before = h;
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder)); // as after a power cut
    CHECK(week(CLAUDE, "a81f36")->count == 50 && week(OPENAI, "o")->count == 1);
    for (int i = 0; i < KNOWN; ++i) {
        const week_t *const old = &before.weeks[i];
        if (!old->count) continue;
        const week_t *const w = find_week(&h, old->provider, old->code);
        CHECK(w && w->count == old->count && w->saved == w->count && w->resets_at == old->resets_at);
        for (int k = 0; w && k < w->count; ++k) CHECK(has(w, k, old->list[k].at, old->list[k].used, old->computers[old->list[k].computer]));
    }
    page_t page;
    for (int i = 0; i < KNOWN; ++i) CHECK(!take_page(&h.weeks[i], &page)); // nothing is written twice
    claude("a81f36", 80, "laptop", t + 51 * 600);
    save();
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    CHECK(week(CLAUDE, "a81f36")->count == 51 && has(week(CLAUDE, "a81f36"), 50, t + 51 * 600, 8000, "laptop"));

    // What does not belong there
    char name[64], line[80];
    snprintf(name, sizeof(name), "claude-a81f36-%lld", (long long)THU_22);
    snprintf(line, sizeof(line), "%lld 8100 laptop\r\n", (long long)t + 52 * 600);
    put(name, "\n\nnonsense\n12 34\n1798380000 99999 laptop\n5 100 laptop\n99999999999999999999999 1 x\n1798210000 100 laptop\n1798700000\n1798700000 -5 x\n1798700000 100x\n");
    put(name, line);
    put(name, "1798700000 81"); // cut off, so nobody knows if it was 81 or 8100
    put("claude-a81f36-", "x\n");
    put("notes.txt", "x\n");
    put("claude-UPPER-1798729200", "x\n");
    put("gemini-a81f36-1798729200", "1798380000 100 laptop\n");
    put("claude-a81f36-1798729200.old", "1798380000 100 laptop\n");
    put("claude-gone-1798729200", "1798380000 100 laptop\n"); // an account that is not on the panel
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    const week_t *const w = week(CLAUDE, "a81f36");
    CHECK(w->count == 52 && has(w, 51, t + 52 * 600, 8100, "laptop"));
    CHECK(!find_week(&h, CLAUDE, "gone"));

    begin(); // names that the panel's own could be mixed up with
    CHECK(!read_name("claude-1-2-3", &(provider_t){0}, name, &(int64_t){0}) && !read_name("", &(provider_t){0}, name, &(int64_t){0}));
    provider_t provider;
    int64_t resets_at;
    CHECK(read_name("openai-0123456789abcdef-1798729200", &provider, name, &resets_at) && provider == OPENAI && resets_at == THU_22 && !strcmp(name, "0123456789abcdef"));
    CHECK(!read_name("openai-0123456789abcdef0-1798729200", &provider, name, &resets_at));
}

static void test_clear(void) // 6.4
{
    begin();
    const int64_t t = START + DAY;
    claude("a", 10, "laptop", t);
    claude("a", 30, "laptop", t + 600);
    take(usage(CLAUDE, "b", 30, THU_22 + DAY, "laptop"), t + 600);
    save();
    CHECK(files() == 2 && clear_week(&panel, "a"));
    clear_readings(&h, "a");
    CHECK(!week(CLAUDE, "a") && week(CLAUDE, "b"));
    claude("a", 31, "laptop", t + 1200);
    CHECK(week(CLAUDE, "a")->count == 1 && has(week(CLAUDE, "a"), 0, t + 1200, 3100, "")); // who used that much has been forgotten
    save();
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    CHECK(files() == 2 && week(CLAUDE, "a")->count == 1 && has(week(CLAUDE, "a"), 0, t + 1200, 3100, ""));

    clear_readings(&h, "a"); // without another report
    save();
    CHECK(files() == 1);
    clear_readings(&h, "a"); // nothing to clear
    save();
    CHECK(files() == 1);

    claude("a", 39, "laptop", t + 1800);
    clear_readings(&h, "a"); // before it was ever written
    save();
    CHECK(files() == 1 && !find_week(&h, CLAUDE, "a")->cleared);

    // Cleared once more while the page is being written
    claude("a", 40, "laptop", t + 2400);
    page_t page;
    week_t *const w = find_week(&h, CLAUDE, "a");
    CHECK(take_page(w, &page) && write_page(folder, &page));
    clear_readings(&h, "a");
    mark_page(&h, &page);
    CHECK(files() == 2 && w->cleared && !w->saved);
    save();
    CHECK(files() == 1 && !w->cleared);
    // The same with a page that removes the file first
    claude("a", 41, "laptop", t + 3600);
    save();
    clear_readings(&h, "a");
    claude("a", 42, "laptop", t + 4200);
    CHECK(take_page(w, &page) && page.cleared && page.count == 1 && write_page(folder, &page));
    clear_readings(&h, "a");
    mark_page(&h, &page);
    CHECK(w->cleared);
    save();
    CHECK(files() == 1);

    // One more reading while the page is being written
    claude("a", 43, "laptop", t + 6000);
    CHECK(take_page(w, &page) && write_page(folder, &page));
    claude("a", 44, "laptop", t + 6600);
    mark_page(&h, &page);
    CHECK(w->saved == 1 && w->count == 2);
    save();
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    CHECK(week(CLAUDE, "a")->count == 2);

    // Flash that does not work
    claude("a", 45, "laptop", t + 7200);
    CHECK(take_page(find_week(&h, CLAUDE, "a"), &page) && !write_page("no/such/folder", &page));
    save();
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    CHECK(week(CLAUDE, "a")->count == 3);
    CHECK(!load_history(&h, &panel, "no/such/folder") && tidy_history("no/such/folder", t) == -1);
    claude("a", 46, "laptop", t + 7800); // a folder in place of the file: it can be neither written nor read nor removed
    char path[600];
    snprintf(path, sizeof(path), "%s/claude-b-%lld", folder, (long long)THU_22 + DAY);
    CHECK(!remove(path) && !_mkdir(path));
    take(usage(CLAUDE, "b", 40, THU_22 + DAY, "laptop"), t + 7800);
    week_t *const b = find_week(&h, CLAUDE, "b");
    CHECK(take_page(b, &page) && !write_page(folder, &page));
    b->cleared = b->resets_at;
    CHECK(take_page(b, &page) && !write_page(folder, &page) && tidy_history(folder, THU_22 + 40 * DAY) == -1);
    h = (history_t){0};
    CHECK(!load_history(&h, &panel, folder) && !week(CLAUDE, "b") && !_rmdir(path));
}

static void test_tidy(void)
{
    begin();
    char name[64];
    for (int i = 0; i < 8; ++i) {
        snprintf(name, sizeof(name), "%s-%d-%lld", i % 2 ? "claude" : "openai", i, (long long)THU_22 - i * WEEK);
        put(name, "1 2 x\n");
    }
    put("notes.txt", "x\n");
    CHECK(files() == 9 && tidy_history(folder, THU_22) == 3 && files() == 6); // 35, 42 and 49 days
    CHECK(tidy_history(folder, THU_22) == 0);
    CHECK(tidy_history(folder, THU_22 + 2 * DAY) == 0 && tidy_history(folder, THU_22 + 2 * DAY + 1) == 1); // more than 30 days
}

static void test_limits(void)
{
    begin();
    char computer[33];
    for (int i = 0; i < 40; ++i) {
        snprintf(computer, sizeof(computer), "computer %d", i);
        claude("a", i + 1, computer, START + DAY + i * 600);
    }
    const week_t *w = week(CLAUDE, "a");
    CHECK(w->count == 40 && has(w, 1, START + DAY + 600, 200, "computer 1") && has(w, 14, START + DAY + 14 * 600, 1500, "computer 14"));
    CHECK(has(w, 15, START + DAY + 15 * 600, 1600, "computer 15") && has(w, 39, START + DAY + 39 * 600, 4000, "computer 15")); // the last line is for all others

    begin(); // OpenAI's numbers can go up and down as often as they like
    for (int i = 0; i < 3 * MOST_READINGS; ++i) take(usage(OPENAI, "o", 10 + i % 2, THU_22, "laptop"), START + DAY + i);
    w = week(OPENAI, "o");
    CHECK(w->count == MOST_READINGS && has(w, w->count - 1, START + DAY + 3 * MOST_READINGS - 1, 1100, "laptop"));
    save();
    const int lines = w->count;
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    CHECK(week(OPENAI, "o")->count == lines);

    begin(); // a ninth account gets the place of the one that the panel forgets
    for (int i = 0; i < KNOWN + 1; ++i) {
        const char code[] = {(char)('a' + i), 0};
        CHECK(take(usage(CLAUDE, code, 10, THU_22 + i * 6 * HOUR, "laptop"), START + 4 * DAY + i) == TAKEN);
        CHECK(place_account(&panel, find_account(&panel, CLAUDE, code), PLACES));
    }
    for (int i = 1; i < KNOWN + 1; ++i) CHECK(week(CLAUDE, (char[]){(char)('a' + i), 0}));
    CHECK(!find_week(&h, CLAUDE, "a"));
}

static void test_removed(void) // acceptance test 18: it comes back with its readings, also after a restart
{
    begin();
    const int64_t t = START + 3 * DAY;
    claude("a", 10, "laptop", t);
    take(usage(CLAUDE, "b", 20, THU_22 - DAY, "laptop"), t);
    CHECK(place_account(&panel, find_account(&panel, CLAUDE, "a"), PLACES) && panel.count == 1);
    claude("a", 12, "mini PC", t + HOUR);
    save();
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
    claude("a", 15, "laptop", t + 2 * HOUR);
    CHECK(panel.count == 1 && place_account(&panel, find_account(&panel, CLAUDE, "a"), 0) && panel.count == 2);
    const week_t *const w = week(CLAUDE, "a");
    CHECK(w && w->count == 3 && has(w, 0, t, 1000, "") && has(w, 1, t + HOUR, 1200, "mini PC") && has(w, 2, t + 2 * HOUR, 1500, "laptop"));
}

static void restart(accounts_t in_flash) // the power was gone. The numbers are saved once a minute, and the readings within a second
{
    panel = in_flash;
    h = (history_t){0};
    CHECK(load_history(&h, &panel, folder));
}

static void test_power_cut(void)
{
    begin(); // the first reading of a week is in flash, and the numbers are still those of the week before
    const int64_t t = THU_22 + HOUR, ends = THU_22 + WEEK;
    claude("a", 90, "laptop", THU_22 - HOUR);
    save();
    const accounts_t old = panel;
    take(usage(CLAUDE, "a", 1, ends, "laptop"), t);
    save();
    restart(old);
    take(usage(CLAUDE, "a", 2, ends + 20, "laptop"), t + HOUR); // another computer, or the same one a little later
    save();
    CHECK(files() == 2);
    restart(panel);
    const week_t *w = week(CLAUDE, "a");
    CHECK(w && w->count == 2 && has(w, 0, t, 100, "laptop") && has(w, 1, t + HOUR, 200, "laptop"));

    accounts_t lost = panel; // the panel had to begin with new numbers, or knows the account again
    lost.count = lost.known = 0;
    restart(lost);
    take(usage(CLAUDE, "a", 3, ends - 30, "mini PC"), t + 2 * HOUR);
    save();
    restart(panel);
    w = week(CLAUDE, "a");
    CHECK(files() == 2 && w && w->count == 3 && has(w, 0, t, 100, "laptop") && has(w, 2, t + 2 * HOUR, 300, ""));

    take(usage(CLAUDE, "b", 50, ends - DAY, "laptop"), t);
    save();
    accounts_t cleared = panel; // "Clear this week" saves the numbers first and then removes the file
    CHECK(files() == 3 && clear_week(&cleared, "a"));
    restart(cleared);
    CHECK(!week(CLAUDE, "a") && week(CLAUDE, "b"));
    save();
    CHECK(files() == 2);
    take(usage(CLAUDE, "a", 4, ends, "laptop"), t + 3 * HOUR);
    save();
    restart(panel);
    w = week(CLAUDE, "a");
    CHECK(w && w->count == 1 && has(w, 0, t + 3 * HOUR, 400, "")); // who used that is forgotten too

    accounts_t gone = panel; // this version of ESP-IDF can lose all numbers. Then the readings are still good
    for (int i = 0; i < gone.known; ++i) gone.list[i].last.weekly = (limit_t){0}, gone.list[i].reported_at = 0;
    const accounts_t before = panel;
    restart(gone);
    save();
    restart(before);
    CHECK(files() == 3 && week(CLAUDE, "a") && week(CLAUDE, "b"));
}

static uint32_t seed = 1;
static int dice(int sides) { seed = seed * 1664525 + 1013904223; return (int)((seed >> 8) % (uint32_t)sides); }

static void test_many_lives(void) // three weeks of random reports, with power cuts at random moments
{
    static const char *const names[] = {"laptop", "mini PC", "workstation 1"};
    int cuts = 0, readings = 0;
    for (int life = 0; life < 20; ++life) {
        begin();
        int64_t now = START + dice(WEEK);
        double used[2] = {0};
        int64_t ends[2] = {THU_22, THU_22 - 2 * DAY};
        while (now < START + 3 * WEEK) {
            now += dice(6) ? 600 + dice(30) : dice(8 * HOUR);
            const int who = dice(2);
            for (int i = 0; i < 2; ++i) while (ends[i] <= now) ends[i] += WEEK, used[i] = 0;
            used[who] += dice(3) ? 0 : dice(400) / 100.0;
            if (used[who] > 100) used[who] = 100;
            if (!dice(400)) used[who] = 0;
            take(usage(who ? OPENAI : CLAUDE, who ? "o" : "a", (int)used[who], ends[who], names[dice(3)]), now);
            if (dice(20)) save();
            if (dice(100)) continue;
            ++cuts;
            save();
            static history_t before;
            before = h;
            h = (history_t){0};
            CHECK(load_history(&h, &panel, folder));
            for (int i = 0; i < panel.count; ++i) {
                const account_t *const a = &panel.list[i];
                const week_t *const old = week_of(&before, a), *const w = week_of(&h, a);
                CHECK(!old == !w && (!w || w->count == old->count));
                for (int k = 0; w && old && k < w->count && k < old->count; ++k, ++readings)
                    CHECK(has(w, k, old->list[k].at, old->list[k].used, old->computers[old->list[k].computer]));
            }
        }
        for (int i = 0; i < panel.count; ++i) { // the last reading is never more than a point or ten minutes behind
            const account_t *const a = &panel.list[i];
            const week_t *const w = week_of(&h, a);
            if (!w) continue;
            CHECK(abs(w->list[w->count - 1].used - a->last.weekly.used) < 100 && w->count <= 1108);
            for (int k = 1; k < w->count; ++k) CHECK(w->list[k].at >= w->list[k - 1].at);
        }
    }
    CHECK(cuts > 100 && readings > 10000);
}

int main(void)
{
    snprintf(folder, sizeof(folder), "%s\\tokentanks-history-%d", getenv("TEMP") ? getenv("TEMP") : ".", _getpid()); // two runs at once don't meet
    _mkdir(folder);
    test_which_readings();
    test_removed();
    test_power_cut();
    test_new_week();
    test_wrong_name();
    test_copy();
    test_files();
    test_clear();
    test_tidy();
    test_limits();
    test_many_lives();
    empty_folder();
    _rmdir(folder);
    printf("readings: %s\n", failures ? "FAILED" : "all right");
    return failures != 0;
}
