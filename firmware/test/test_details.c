// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// Bangkok, whatever the time zone of this computer. Or a place where the clock is changed at some moment
static int hours = 7, hours_later = 7;
static time_t changed_at;
static struct tm *localtime_r(const time_t *t, struct tm *out)
{
    const time_t there = *t + (*t < changed_at ? hours : hours_later) * 3600;
    *out = *gmtime(&there);
    return out;
}
#include "../main/rules.c"
#include "../main/history.c"
#include "../main/details.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

// Saturday 26 December 2026, 12:30 in Bangkok, as in the PRD's example (6.1)
static const int64_t NOW = 1798263000;
static const int64_t THU_22 = 1798729200, MON_09 = 1798423200, WED_08 = 1798592400, THU_03 = 1798660800;

static accounts_t panel;
static history_t h;
static week_t copy;
static const account_t *shown; // the last one

static void begin(void) { panel = (accounts_t){0}; h = (history_t){0}; }

static result_t take(provider_t provider, const char *code, double used, int64_t resets_at, const char *computer, bool live, int64_t now) // as in accounts.c
{
    report_t r = {.provider = provider, .weekly = {(int)(used * 100 + 0.5), resets_at}, .banked_resets = -1, .live = live};
    strcpy(r.code, code);
    strcpy(r.computer, computer);
    const account_t *const before = find_account(&panel, provider, code);
    const int64_t known_at = before ? before->reported_at : 0;
    const result_t result = take_report(&panel, &r, now);
    if (result == TAKEN) add_reading(&h, &panel, &r, known_at);
    return result;
}

#pragma GCC diagnostic ignored "-Wmissing-field-initializers" // most samples leave out "idle"

// Hours since the week began, used, who said so, and whether that was only the last number of an idle session
typedef struct { double hour, used; const char *computer; bool idle; } sample_t;

// The design's sample week
static const sample_t A[] = {{-1, 0, "laptop"}, {11, 0, "laptop"}, {14, 8, "MacBook Pro"}, {19, 19, "Workstation 1"}, {24, 26, "MacBook Pro"},
    {35, 26, "laptop"}, {36.9, 32, "MacBook Pro"}, {37, 36, "Workstation 1"}, {37.1, 38, "Windows laptop"}, {38.5, 45, "Windows laptop"}, {0, -1, 0}};
static const sample_t B[] = {{-1, 0, "laptop"}, {6, 5, "Mini PC"}, {12, 9, "Workstation 3"}, {24, 9, "Mini PC"}, {32, 14, "Mini PC"}, {48, 14, "Mini PC"}, {54, 17, "Workstation 3"},
    {72, 17, "Mini PC"}, {80, 21, "Workstation 3"}, {100, 23, "Mini PC"}, {106, 28, "Mini PC"}, {123.5, 28, "Mini PC"}, {0, -1, 0}};
static const sample_t O[] = {{-1, 0, "laptop"}, {4, 4, "laptop"}, {10, 9, "laptop"}, {15.9, 10, "laptop"}, {26, 11, "laptop"}, {34, 20, "laptop"},
    {39.9, 21, "laptop"}, {50, 22, "laptop"}, {58, 30, "laptop"}, {63.9, 31, "laptop"}, {72, 33, "laptop"}, {76.5, 37, "laptop"}, {0, -1, 0}};

static void replay(provider_t provider, const char *code, int64_t resets_at, const sample_t *s)
{
    for (; s->used >= 0; ++s) {
        const int64_t at = resets_at - WEEK + llround(s->hour * HOUR);
        take(provider, code, s->used, s->hour < 0 ? resets_at - WEEK : resets_at, s->computer, !s->idle, at);
    }
}

static details_t d;

static bar_t bar = {.news = "No Wi-Fi for 12 min"};
static int64_t until; // from when on the login on the owner's server can end (U-13)

static void show(provider_t provider, const char *code, int64_t now, bool no_network)
{
    shown = find_account(&panel, provider, code);
    copy_week(&h, shown, &copy);
    details_of(&d, shown, &copy, now, &bar, no_network, until);
}

static bool goes(const spot_t *spots, int count) // the chart's line
{
    bool right = d.spots == count;
    for (int i = 0; i < count && i < d.spots; ++i) right = right && d.level[i].x == spots[i].x && d.level[i].y == spots[i].y;
    if (right) return true;
    for (int i = 0; i < d.spots; ++i) printf("{%d, %d}, ", d.level[i].x, d.level[i].y);
    printf("\n");
    return false;
}
#define GOES(...) goes((const spot_t[]){__VA_ARGS__}, (int)(sizeof((const spot_t[]){__VA_ARGS__}) / sizeof(spot_t)))

static void test_chart(void)
{
    begin();
    replay(CLAUDE, "a", THU_22, A); // the design: x = 4 px for an hour, y = 1.68 px for a point
    show(CLAUDE, "a", NOW, false);
    CHECK(GOES({0, 0}, {44, 0}, {56, 13}, {76, 32}, {96, 44}, {140, 44}, {148, 54}, {148, 64}, {154, 76}));
    CHECK(!strcmp(d.days[0].name, "Fri") && d.days[0].x == 56 && !d.days[0].today); // two hours of Thursday have no name
    CHECK(!strcmp(d.days[1].name, "Sat") && d.days[1].x == 152 && d.days[1].today);
    CHECK(!strcmp(d.days[6].name, "Thu") && d.days[6].x == 628 && !d.days[7].name[0]);
}

static const char *split(void) // "laptop 3, MacBook Pro 1", or "We to Fr 40, Sa 2, Su -"
{
    static char out[500];
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < MOST_PARTS && d.parts[i].name[0]; ++i) {
        if (i && i < d.together) continue; // part of the first one
        n += (size_t)snprintf(out + n, sizeof(out) - n, "%s%s", i ? ", " : "", d.parts[i].name);
        if (d.together && !i) n += (size_t)snprintf(out + n, sizeof(out) - n, " to %s", d.parts[d.together - 1].name);
        n += (size_t)snprintf(out + n, sizeof(out) - n, d.parts[i].percent < 0 ? " -" : " %d", d.parts[i].percent);
    }
    return out;
}

// All words but those in the chart: headline | explanation | who used it | facts
static const char *words(void)
{
    static char out[1000];
    size_t n = (size_t)snprintf(out, sizeof(out), "%s | %s | %s%s%s", d.headline, d.explanation, d.used, split()[0] ? ": " : "", split());
    for (int i = 0; i < MOST_FACTS && d.facts[i].name[0]; ++i)
        n += (size_t)snprintf(out + n, sizeof(out) - n, "%s%s %s", i ? "; " : " | ", d.facts[i].name, d.facts[i].value);
    return out;
}

static bool says(const char *expected)
{
    if (!strcmp(words(), expected)) return true;
    printf("is:     %s\nshould: %s\n", words(), expected);
    return false;
}

// ---- Who used it, when, and since when that counts (D-2, D-7, acceptance test 15) ----

static bool tells(double since, const char *expected) // since: hours since the week began
{
    const use_t u = use_of(shown, &copy);
    const bool right = !strcmp(split(), expected) && u.since == u.start + llround(since * HOUR);
    if (!right) printf("is:     since %.2f, %s\nshould: since %.2f, %s\n", (double)(u.since - u.start) / HOUR, split(), since, expected);
    return right;
}

static void story(provider_t provider, int64_t resets_at, const sample_t *s)
{
    begin();
    replay(provider, "a", resets_at, s);
    show(provider, "a", find_account(&panel, provider, "a")->reported_at, false);
}
#define STORY(provider, resets_at, ...) story(provider, resets_at, (const sample_t[]){__VA_ARGS__, {0, -1, 0, 0}})

static void test_split(void)
{
    static const char L[] = "laptop", M[] = "MacBook Pro", X[] = "Mini PC";
    story(CLAUDE, THU_22, A);
    CHECK(tells(0, "MacBook Pro 21, Workstation 1 15, Windows laptop 9"));
    // The limit was reset early. What follows starts again, also when only an idle session goes on with the old number
    STORY(CLAUDE, THU_22, {-1, 0, L}, {10, 20, L}, {30, 40, M}, {30.1, 1, M}, {36, 4, L});
    CHECK(tells(30.1, "laptop 3, MacBook Pro 1") && GOES({0, 0}, {40, 34}, {120, 67}, {120, 2}, {144, 7}));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {20, 50, L}, {24, 0, L}, {60, 70, M}, {80, 2, X}, {90, 12, X}, {100, 20, L});
    CHECK(tells(80, "Mini PC 12, laptop 8"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {24, 60, L}, {48, 95, L}, {49, 0, L}, {60, 0, L}, {69, 10, M}, {80, 10, M}, {88.9, 30, L}, {89, 95, X, true});
    CHECK(tells(49, "Mini PC 65, laptop 20, MacBook Pro 10"));
    take(CLAUDE, "a", 30, THU_22, L, true, THU_22 - WEEK + 89 * HOUR + 360);
    show(CLAUDE, "a", THU_22 - WEEK + 89 * HOUR + 360, false);
    CHECK(tells(49, "laptop 20, MacBook Pro 10") && !strncmp(words(), "Lasts until it resets | About 11%", 33));
    STORY(CLAUDE, THU_03, {-1, 0, L}, {10, 40, L}, {20, 0, L}, {30, 0, L}, {39, 12, L}, {101.9, 40, X, true}, {102, 14, L});
    CHECK(tells(20, "laptop 12, Mini PC 2"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {20, 50, L}, {24, 0, L}, {30, 5, L}); // the line stays level until then, and goes straight up
    CHECK(tells(24, "laptop 5") && GOES({0, 0}, {80, 84}, {96, 84}, {96, 0}, {120, 8}));
    STORY(CLAUDE, THU_22, {38.5, 60, X, true}, {39, 5, L}); // the first number that the panel gets is that of an idle session
    CHECK(tells(0, "not recorded 5"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {69, 1, L}, {72, 20, L, true}, {83.99, 1, L});
    CHECK(tells(0, "laptop 1"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {69, 1, L}, {72, 20, L, true}, {84, 1, L}); // 12 hours: then it was used, and reset
    CHECK(tells(84, "laptop 1"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {1, 0, L}, {4, 20, L}, {7, 45, M}, {10, 60, L}, {10.5, 1, L}); // no 12 hours, but in steps
    CHECK(tells(10.5, "laptop 1") && GOES({0, 0}, {4, 0}, {16, 34}, {28, 76}, {40, 101}, {42, 101}, {42, 2}));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {60, 0, L}, {64, 50, L}, {71, 100, L}, {71.5, 1, L}); // all of it on one day
    CHECK(tells(71.5, "laptop 1"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {1, 0, L}, {2, 30, L}, {3, 40, L}, {4, 2, L}, {5, 6, M}, {6, 14, L}, {6.5, 0, L}, {7, 1, M}); // twice a day
    CHECK(tells(6.5, "MacBook Pro 1"));
    // It was reset while nobody reported: some time after the last report
    STORY(CLAUDE, THU_03, {-1, 0, L}, {39, 89, L}, {102, 31, L});
    CHECK(tells(39, "not recorded 31") && GOES({0, 0}, {156, 150}, {156, 0}, {408, 52}) && !strncmp(words(), "Lasts until it resets | About 37%", 33));
    // Nobody reported for half a day, and now more is used. Two points can be from the first minutes
    STORY(CLAUDE, THU_22, {-1, 0, L}, {1, 0, L}, {10, 6, L}, {14, 10, M}, {62, 44, X}, {63, 46, L});
    CHECK(tells(0, "laptop 8, MacBook Pro 4, not recorded 34"));
    STORY(CLAUDE, THU_22, {-30, 70, L}, {38.5, 21, X}, {38.75, 22, M});
    CHECK(tells(0, "MacBook Pro 1, not recorded 21") && d.parts[1].unknown && !d.parts[0].unknown && !d.level[0].x);
    STORY(CLAUDE, THU_22, {-1, 0, L}, {10, 10, L}, {21.99, 13, X});
    CHECK(tells(0, "laptop 10, Mini PC 3"));
    STORY(CLAUDE, THU_22, {-1, 0, L}, {10, 10, L}, {22, 12, X});
    CHECK(tells(0, "laptop 10, Mini PC 2"));
    // The panel did not know the account before, or only the numbers of another one (D-8)
    STORY(CLAUDE, THU_22, {38.5, 40, M}, {39, 45, L});
    CHECK(tells(0, "laptop 5, not recorded 40") && GOES({154, 67}, {156, 76}));
    begin();
    take(CLAUDE, "a", 90, MON_09, L, false, THU_22 - WEEK - 30 * HOUR);
    take(CLAUDE, "b", 91, MON_09, L, false, NOW - 60);
    take(CLAUDE, "a", 40, THU_22, M, false, NOW);
    show(CLAUDE, "a", NOW, false);
    CHECK(tells(0, "not recorded 40") && d.level[0].x == 154);
    // "Clear this week"
    begin();
    replay(CLAUDE, "a", THU_22, A);
    clear_week(&panel, "a");
    clear_readings(&h, "a");
    take(CLAUDE, "a", 45, THU_22, X, true, NOW + 600);
    take(CLAUDE, "a", 50, THU_22, L, true, NOW + 6 * HOUR);
    show(CLAUDE, "a", NOW + 6 * HOUR, false);
    CHECK(tells(0, "laptop 5, not recorded 45"));
    // The first start with a version that keeps readings: the account is known, and nothing else
    begin();
    replay(CLAUDE, "a", THU_22, A);
    h = (history_t){0};
    show(CLAUDE, "a", NOW, false);
    CHECK(tells(0, "not recorded 45") && GOES({154, 76}));
    // After a power cut, the readings can know more than the account. An idle session is the first to report
    static const sample_t before[] = {{-1, 0, L}, {5, 0, L}, {12, 20, L}, {27, 20, L}, {37.5, 38, L}, {38.5, 40, L, true}, {0, -1, 0}};
    for (int number = 41; number <= 43; number += 2) {
        begin();
        replay(CLAUDE, "a", THU_22, before);
        const accounts_t saved = panel;
        take(CLAUDE, "a", 45, THU_22, M, false, NOW + 20);
        panel = saved;
        take(CLAUDE, "a", number, THU_22, X, false, NOW + 90);
        show(CLAUDE, "a", NOW + 90, false);
        CHECK(tells(0, number == 41 ? "laptop 40, MacBook Pro 1" : "laptop 40, MacBook Pro 3"));
    }
    // The clock was set back
    STORY(CLAUDE, THU_22, {-1, 0, L}, {5, 0, L}, {12, 20, L}, {27, 20, L}, {38.5, 40, L}, {38.499, 42, M});
    CHECK(tells(0, "laptop 40, MacBook Pro 2"));
    // Half a point that the tank shows belongs to the computer that has used it, not to the next one that reports
    STORY(CLAUDE, THU_22, {-1, 0, L}, {5, 0, L}, {12, 10, L}, {12.05, 10.5, L, true}, {12.1, 10.5, X});
    CHECK(tells(0, "laptop 11"));
    // More computers than lines
    STORY(CLAUDE, THU_22, {-1, 0, L}, {5, 0, L}, {12, 20, L}, {14, 32, M}, {16, 39, X}, {18, 43, "Workstation 1"}, {20, 46, "Workstation 3"}, {22, 48, "Windows laptop"});
    CHECK(tells(0, "laptop 20, MacBook Pro 12, Mini PC 7, Workstation 1 4, 2 others 5"));

    // OpenAI, by day: what the chart's line falls on it
    story(OPENAI, WED_08, O);
    CHECK(tells(0, "We 10, Th 11, Fr 10, Sa 6, Su -, Mo -, Tu -, We -"));
    STORY(OPENAI, WED_08, {-1, 0, L}, {4, 2, L}, {12, 5, L}, {24, 8, L}, {34, 13, L}, {58, 19, L}, {121, 49, L}); // nobody reported at the weekend
    CHECK(tells(0, "We 6, Th 9, Fr 7, Sa 11, Su 12, Mo 4, Tu -, We -"));
    STORY(OPENAI, WED_08, {-1, 0, L}, {16, 9, L}, {39, 21, L}, {43, 25, L});
    CHECK(tells(0, "We 9, Th 13, Fr 3, Sa -, Su -, Mo -, Tu -, We -"));
    STORY(OPENAI, WED_08, {-1, 0, L}, {10, 9, L}, {16, 12, L}, {30, 39, L}, {35, 41, L}, {41, 40, L}); // a correction
    CHECK(tells(0, "We 12, Th 28, Fr 0, Sa -, Su -, Mo -, Tu -, We -"));
    STORY(OPENAI, THU_22, {-1, 0, L}, {30, 40, L}, {50, 37, L}); // and a reset
    CHECK(tells(30, "Sa 37, Su 0, Mo -, Tu -, We -, Th -"));
    STORY(OPENAI, THU_22, {-1, 0, L}, {30, 40, L}, {49, 4, L}, {51, 2, L}); // both: the reset counts from where the chart shows it
    CHECK(tells(49, "Sa 2, Su 0, Mo -, Tu -, We -, Th -") && GOES({0, 0}, {120, 67}, {196, 67}, {196, 3}, {204, 3}));
    STORY(OPENAI, WED_08, {-1, 0, L}, {34, 13, L}); // nobody reported on the first day
    CHECK(tells(0, "We 6, Th 7, Fr -, Sa -, Su -, Mo -, Tu -, We -") && d.parts[1].today && !d.parts[0].today);
    STORY(OPENAI, WED_08, {109, 40, L}, {125, 45, L}); // new on a Sunday
    CHECK(tells(0, "We to Su 41, Mo 4, Tu -, We -") && d.parts[0].unknown);
    STORY(OPENAI, WED_08, {52, 0, L}, {58, 6, L}); // new, but nothing was used before
    CHECK(tells(0, "We 0, Th 0, Fr 6, Sa -, Su -, Mo -, Tu -, We -") && !d.parts[0].unknown);
    STORY(OPENAI, WED_08, {6, 5, L}, {16, 9, L}, {30, 12, L}); // new on the first day
    CHECK(tells(0, "We 9, Th 3, Fr -, Sa -, Su -, Mo -, Tu -, We -") && !d.parts[0].unknown);
}

// ---- Every state in its exact words (PRD 6.3) ----

static int64_t dec(int day, int hour, int minute) { return NOW + (day - 26) * DAY + (hour - 12) * HOUR + (minute - 30) * MINUTE; } // 32 is 1 January

static account_t one; // made directly, because few of these states can be reached with a few reports
static week_t *const its = &h.weeks[0];

static void is(provider_t provider, double used, int64_t resets_at, int64_t reported_at, const char *computer)
{
    one = (account_t){.last = {.provider = provider, .code = "a", .weekly = {(int)(used * 100 + 0.5), resets_at}, .banked_resets = -1}, .reported_at = reported_at, .letter = 'A'};
    strcpy(one.last.computer, computer);
    h = (history_t){0};
    *its = (week_t){.provider = provider, .code = "a", .resets_at = resets_at};
}

// A reading. As long as nobody uses anything, there is one every ten hours too, so that everything is recorded
static void had(int64_t at, double used, const char *computer)
{
    const int who = computer[0] ? line_of(its, computer) : 0;
    if (who) for (int64_t t = its->count ? its->list[its->count - 1].at : its->resets_at - WEEK; (t += 10 * HOUR) < at;) append(its, t, its->count ? its->list[its->count - 1].used : 0, who);
    append(its, at, (int)(used * 100 + 0.5), who);
}

static void look(int64_t now, bool no_network) { copy_week(&h, &one, &copy); details_of(&d, &one, &copy, now, &bar, no_network, until); }
static bool then(int64_t now, const char *expected) { look(now, false); return says(expected); }
static bool offline(int64_t now, const char *expected) { look(now, true); return says(expected); }

static void test_login(void) // U-13: it takes the place of the parts
{
    static const char facts[] = "Resets in 3 days 5 h; Your pace 9% a day; Safe pace 20% a day; Last report 5 min ago";
    const int64_t sunday = dec(27, 21, 40);
    char expected[400];
    is(CLAUDE, 35, dec(31, 3, 0), dec(27, 21, 35), "laptop");
    had(dec(24, 3, 5), 0, "laptop"), had(dec(27, 21, 35), 35, "laptop");
    until = dec(31, 0, 0); // the last whole day before that is Wednesday, so it is time from Monday on
    snprintf(expected, sizeof(expected), "Lasts until it resets | About 35%% will be left then, if you keep this pace | 35%% used, by computer: laptop 35 | %s", facts);
    CHECK(then(sunday, expected) && !d.login[0] && !d.tank.small);
    until -= 1;
    snprintf(expected, sizeof(expected), "Lasts until it resets | About 35%% will be left then, if you keep this pace | Login on your server | %s", facts);
    CHECK(then(sunday, expected) && !strcmp(d.login, "can end on Wed 30 Dec") && !strcmp(d.tank.second, "sign in by Tue") && d.chart && d.spots);
    until = sunday + 1;
    CHECK(then(sunday, expected) && !strcmp(d.login, "can end on Sun 27 Dec") && !strcmp(d.tank.second, "sign in today"));
    until = sunday;
    CHECK(then(sunday, expected) && !strcmp(d.login, "can end any time") && !strcmp(d.tank.second, "sign in again"));
    look(dec(27, 22, 35) - 1, false);
    CHECK(!strcmp(d.login, "can end any time"));
    CHECK(then(dec(27, 22, 35), "No report for 1 h | Is laptop awake and signed in? | Login on your server | Resets in 3 days 4 h; Last report 1 h ago") && !strcmp(d.login, "has probably ended"));
    CHECK(then(dec(31, 4, 0), "Was reset today 03:00 | Probably full again. No new report since then. | Login on your server | Last report 3 days ago") && !strcmp(d.login, "has probably ended"));
    bar.cut_off = true; // the server is away, but another computer still reports other accounts: that says nothing about the login
    CHECK(then(dec(28, 0, 35), "No report for 3 h | Is laptop awake and signed in? | Login on your server | Resets in 3 days 2 h; Last report 3 h ago") && !strcmp(d.login, "can end any time"));
    bar = (bar_t){.news = "Server not reached for 3 h", .trouble = true, .no_server = true, .cut_off = true};
    CHECK(then(dec(28, 0, 35), "Server not reached for 3 h | The numbers are from Sun 21:35 | Login on your server | Resets in 3 days 2 h; Last report 3 h ago") && !strcmp(d.login, "can end any time"));
    bar = (bar_t){.news = "No Wi-Fi for 12 min"};
    CHECK(then(0, "No Wi-Fi for 12 min | The numbers are from Sun 27 Dec, 21:35 | ") && !d.login[0]);
    until = dec(38, 8, 0);
    look(dec(35, 0, 0), false);
    CHECK(!strcmp(d.login, "can end on Thu 7 Jan"));
    is(CLAUDE, 0, 0, dec(27, 21, 35), "laptop"), until = sunday;
    CHECK(then(sunday, "Waiting for the next report | Its numbers were cleared | Login on your server | Last report 5 min ago") && !strcmp(d.login, "can end any time"));
    until = 0;
}

static void test_words(void)
{
    const int64_t sunday = dec(27, 21, 40);
    // Cleared
    is(CLAUDE, 0, 0, dec(27, 21, 35), "laptop");
    CHECK(then(sunday, "Waiting for the next report | Its numbers were cleared |  | Last report 5 min ago"));
    CHECK(offline(sunday, "Waiting for the next report | No Wi-Fi for 12 min |  | Last report 5 min ago"));
    CHECK(then(0, "Waiting for the next report | No Wi-Fi for 12 min | "));
    // The time is not known
    is(CLAUDE, 35, dec(31, 3, 0), dec(27, 21, 35), "laptop");
    CHECK(then(0, "No Wi-Fi for 12 min | The numbers are from Sun 27 Dec, 21:35 | "));
    is(CLAUDE, 35, dec(38, 3, 0), dec(33, 12, 30), "laptop");
    CHECK(then(0, "No Wi-Fi for 12 min | The numbers are from Sat 2 Jan, 12:30 | "));
    // Reset, and no report since then
    is(CLAUDE, 100, dec(28, 13, 0), dec(27, 19, 30), "workstation 1");
    CHECK(then(dec(28, 14, 0), "Was reset today 13:00 | Probably full again. No new report since then. |  | Last report 18 h ago"));
    CHECK(d.chart && !d.spots && !d.dot.x && !d.blank.from && d.blank.to == CHART_W && !strcmp(d.blank.text, "no report\nsince Sun 19:30"));
    CHECK(!strcmp(d.days[0].name, "Tue") && d.days[0].x == 92 && !strcmp(d.days[6].name, "Mon") && d.days[6].x == 646); // of the new week
    CHECK(then(dec(29, 8, 0), "Was reset Monday 13:00 | Probably full again. No new report since then. |  | Last report 1 day ago") && d.days[0].today);
    CHECK(then(dec(34, 13, 0), "Was reset 28 Dec | Probably full again. No new report since then. |  | Last report 6 days ago"));
    CHECK(then(dec(43, 14, 0), "Was reset 28 Dec | Probably full again. No new report since then. |  | Last report 15 days ago"));
    CHECK(!strcmp(d.days[0].name, "Tue") && d.days[0].today && d.days[0].x == 92 && !strcmp(d.blank.text, "no report\nsince 27 Dec")); // Tue 12 Jan
    CHECK(offline(dec(28, 14, 0), "Was reset today 13:00 | Probably full again. No Wi-Fi for 12 min. |  | Last report 18 h ago"));
    is(OPENAI, 37, dec(27, 8, 0), dec(26, 12, 30), "laptop"), one.last.banked_resets = 1; // its next week starts on first use
    CHECK(then(dec(28, 14, 0), "Was reset Sunday 08:00 | Probably full again. No new report since then. |  | Last report 2 days ago; Banked resets 1"));
    CHECK(!d.dot.x && d.blank.to == CHART_W && !strcmp(d.days[0].name, "first use") && !d.days[2].name[0]);
    // No network
    is(CLAUDE, 35, dec(31, 3, 0), dec(27, 21, 35), "laptop");
    had(dec(24, 3, 5), 0, "laptop"), had(dec(27, 21, 35), 35, "laptop");
    CHECK(offline(sunday, "No Wi-Fi for 12 min | The numbers are from 21:35 | 35% used, by computer: laptop 35 | Resets in 3 days 5 h; Last report 5 min ago"));
    CHECK(!strcmp(d.blank.text, "no report\nsince 21:35"));
    CHECK(offline(dec(28, 21, 0), "No Wi-Fi for 12 min | The numbers are from Sun 21:35 | 35% used, by computer: laptop 35 | Resets in 2 days 6 h; Last report 23 h ago"));
    CHECK(!d.end.x && d.dot.x == 362 && d.blank.from == 362 && d.blank.to == CHART_W && !strcmp(d.blank.text, "no report\nsince Sun 21:35"));
    is(CLAUDE, 100, dec(28, 13, 0), dec(27, 19, 30), "workstation 1"), had(dec(27, 19, 30), 100, "workstation 1");
    CHECK(offline(sunday, "No Wi-Fi for 12 min | The numbers are from 19:30 | 100% used, by computer: workstation 1 100 | Resets in 15 h 20 min; Last report 2 h ago"));
    // No report for an hour
    is(CLAUDE, 43, dec(31, 3, 0), dec(28, 9, 55), "laptop"), had(dec(27, 21, 45), 35, ""), had(dec(28, 9, 55), 43, "laptop");
    CHECK(then(dec(28, 10, 55) - 1, "Lasts until it resets | About 30% will be left then, if you keep this pace | 43% used, by computer: laptop 8, not recorded 35 | "
               "Resets in 2 days 16 h; Your pace 10% a day; Safe pace 21% a day; Last report 59 min ago"));
    CHECK(then(dec(28, 10, 55), "No report for 1 h | Is laptop awake and signed in? | 43% used, by computer: laptop 8, not recorded 35 | Resets in 2 days 16 h; Last report 1 h ago"));
    CHECK(!d.end.x && d.dot.x == 412 && d.blank.from == 412 && d.blank.to == CHART_W && !strcmp(d.blank.text, "no report\nsince 09:55"));
    bar = (bar_t){.news = "Server not reached for 3 h", .trouble = true, .no_server = true}; // that says more
    CHECK(then(dec(28, 13, 0), "Server not reached for 3 h | The numbers are from 09:55 | 43% used, by computer: laptop 8, not recorded 35 | Resets in 2 days 14 h; Last report 3 h ago"));
    CHECK(then(dec(31, 4, 0), "Was reset today 03:00 | Probably full again. Server not reached for 3 h. |  | Last report 2 days ago"));
    bar = (bar_t){.news = "The new version is installed", .begins = true, .cut_off = true}; // the panel was off for a while. The bar has other news
    CHECK(then(dec(28, 13, 0), "Getting the numbers | The numbers are from 09:55 | 43% used, by computer: laptop 8, not recorded 35 | Resets in 2 days 14 h; Last report 3 h ago"));
    CHECK(then(dec(31, 4, 0), "Was reset today 03:00 | Probably full again. Getting the numbers. |  | Last report 2 days ago"));
    CHECK(then(0, "The new version is installed | The numbers are from Mon 28 Dec, 09:55 | "));
    bar = (bar_t){.news = "No Wi-Fi for 12 min", .no_wifi = true, .begins = true, .cut_off = true};
    CHECK(offline(dec(28, 13, 0), "No Wi-Fi for 12 min | The numbers are from 09:55 | 43% used, by computer: laptop 8, not recorded 35 | Resets in 2 days 14 h; Last report 3 h ago"));
    bar = (bar_t){.news = "No Wi-Fi for 12 min"};
    look(dec(28, 10, 0), false);
    CHECK(d.blank.from == 0 && d.blank.to == d.level[0].x && d.blank.to == 363 && !strcmp(d.blank.text, "not recorded\nbefore Sun 21:45") && d.parts[1].unknown && !d.parts[0].unknown);
    CHECK(then(dec(29, 9, 55), "No report for 1 day | Is laptop awake and signed in? | 43% used, by computer: laptop 8, not recorded 35 | Resets in 1 day 17 h; Last report 1 day ago"));
    CHECK(!d.end.x && d.dot.x == 412 && d.blank.from == 412 && !strcmp(d.blank.text, "no report\nsince Mon 09:55"));
    is(CLAUDE, 45, dec(31, 22, 0), dec(25, 12, 30), "workstation-linux-gpu-number-01x"), had(dec(25, 12, 30), 45, "workstation-linux-gpu-number-01x");
    CHECK(then(dec(27, 12, 30), "No report for 2 days | Is workstation-linux-gpu-number-01x awake and signed in? | 45% used, by computer: workstation-linux-gpu-number-01x 45 | Resets in 4 days 9 h; Last report 2 days ago"));
    is(CLAUDE, 100, dec(29, 6, 0), dec(27, 21, 45), "laptop"), had(dec(27, 21, 45), 100, "");
    CHECK(then(dec(28, 22, 0), "No report for 1 day | Nothing was left. It resets on Tuesday at 06:00. | 100% used, by computer: not recorded 100 | Resets in 8 h; Last report 1 day ago"));
    is(OPENAI, 30, dec(28, 8, 0), dec(24, 18, 0), "laptop"), one.last.banked_resets = 1;
    had(dec(21, 18, 0), 9, "laptop"), had(dec(22, 18, 0), 20, "laptop"), had(dec(23, 18, 0), 25, "laptop"), had(dec(24, 18, 0), 30, "laptop");
    CHECK(then(NOW, "No report for 1 day | Is laptop awake and signed in? | 30% used, by day: Mo 9, Tu 11, We 5, Th 5, Fr -, Sa -, Su -, Mo - | Resets in 1 day 19 h; Last report 1 day ago; Banked resets 1"));
    // Not started
    is(OPENAI, 0, dec(34, 21, 35), dec(27, 21, 35), "laptop"), one.not_started = true, one.last.banked_resets = 1;
    CHECK(then(sunday, "Its week has not started | It starts on first use and lasts 7 days |  | Last report 5 min ago; Banked resets 1"));
    CHECK(d.chart && !d.spots && d.dot.x == 8 && !d.dot.y && !d.end.x && !d.blank.to && !strcmp(d.days[1].name, "7 days later"));
    CHECK(offline(sunday, "No Wi-Fi for 12 min | The numbers are from 21:35 |  | Last report 5 min ago; Banked resets 1"));
    CHECK(then(dec(29, 21, 40), "No report for 2 days | Is laptop awake and signed in? |  | Last report 2 days ago; Banked resets 1"));
    CHECK(then(dec(36, 21, 40), "No report for 9 days | Is laptop awake and signed in? |  | Last report 9 days ago; Banked resets 1")); // that was no reset
    is(OPENAI, 0, dec(34, 21, 35), dec(27, 21, 35), "laptop"), one.not_started = true, one.last.banked_resets = 0;
    CHECK(then(sunday, "Its week has not started | It starts on first use and lasts 7 days |  | Last report 5 min ago; Banked resets 0"));
    // Nothing left. Then neither the pace nor another limit matters
    is(CLAUDE, 100, dec(28, 13, 0), dec(27, 21, 35), "laptop"), had(dec(24, 9, 0), 100, "laptop");
    one.last.fable = (limit_t){4000, dec(28, 13, 0)}, its->fable_at = one.reported_at, one.last.five_hour = (limit_t){6500, dec(28, 13, 0)};
    CHECK(then(sunday, "Nothing left | It resets on Monday at 13:00 | 100% used, by computer: laptop 100 | Resets in 15 h 20 min; Last report 5 min ago"));
    one.reported_at = dec(28, 7, 58);
    CHECK(then(dec(28, 7, 59), "Nothing left | It resets at 13:00 | 100% used, by computer: laptop 100 | Resets in 5 h 1 min; Last report 1 min ago"));
    is(CLAUDE, 99.6, dec(34, 13, 40), dec(27, 21, 39), "workstation 1"), had(dec(27, 15, 0), 20, "laptop"), had(dec(27, 21, 39), 99.6, "workstation 1");
    CHECK(then(sunday, "Nothing left | It resets next Sunday at 13:40 | 100% used, by computer: workstation 1 80, laptop 20 | Resets in 6 days 16 h; Last report 1 min ago"));
    // The 5-hour limit has less left than the week
    is(CLAUDE, 45, dec(31, 3, 0), dec(27, 21, 35), "laptop"), had(dec(27, 21, 35), 45, "laptop");
    one.last.five_hour = (limit_t){9700, dec(27, 23, 40)};
    CHECK(then(sunday, "3% left until 23:40 | That is the 5-hour limit. The week has 55% left. | 45% used, by computer: laptop 45 | "
               "Resets in 3 days 5 h; Your pace 12% a day; Safe pace 17% a day; Last report 5 min ago"));
    CHECK(offline(sunday, "No Wi-Fi for 12 min | The numbers are from 21:35 | 45% used, by computer: laptop 45 | Resets in 3 days 5 h; Last report 5 min ago; 5-hour limit 3% until 23:40"));
    one.last.five_hour.used = 10000;
    CHECK(then(sunday, "Nothing left until 23:40 | That is the 5-hour limit. The week has 55% left. | 45% used, by computer: laptop 45 | "
               "Resets in 3 days 5 h; Your pace 12% a day; Safe pace 17% a day; Last report 5 min ago"));
    one.last.five_hour.used = 4400; // it has more left than the week, so it does not matter
    CHECK(then(sunday, "Lasts until it resets | About 17% will be left then, if you keep this pace | 45% used, by computer: laptop 45 | "
               "Resets in 3 days 5 h; Your pace 12% a day; Safe pace 17% a day; Last report 5 min ago"));
    // The first 12 hours
    is(CLAUDE, 3, dec(34, 16, 40), dec(27, 21, 39), "laptop"), had(dec(27, 17, 0), 0, "laptop"), had(dec(27, 21, 39), 3, "laptop");
    CHECK(then(sunday, "New week | Too soon for a forecast | 3% used, by computer: laptop 3 | Resets in 6 days 19 h; Your pace 3% in 5 h; Safe pace 14% a day; Last report 1 min ago"));
    is(CLAUDE, 40, dec(34, 15, 40), dec(27, 21, 39), "workstation 1"), had(dec(27, 17, 0), 25, "laptop"), had(dec(27, 21, 39), 40, "workstation 1");
    CHECK(then(sunday, "New week | 40% is used already. Too soon for a forecast. | 40% used, by computer: laptop 25, workstation 1 15 | "
               "Resets in 6 days 18 h; Your pace 40% in 6 h; Safe pace 9% a day; Last report 1 min ago"));
    is(CLAUDE, 0, dec(34, 21, 0), dec(27, 21, 39), "laptop"), had(dec(27, 21, 9), 0, "laptop");
    CHECK(then(sunday, "New week | Too soon for a forecast | Nothing used | Resets in 6 days 23 h; Your pace 0% in 40 min; Safe pace 14% a day; Last report 1 min ago"));
    one.last.weekly.used = 40;
    CHECK(then(sunday, "New week | Too soon for a forecast | Under 1% used | Resets in 6 days 23 h; Your pace 0% in 40 min; Safe pace 14% a day; Last report 1 min ago"));
    is(CLAUDE, 3, dec(28, 9, 0), dec(26, 12, 28), "laptop"); // reset early 3 hours ago
    had(dec(21, 17, 0), 14, "laptop"), had(dec(25, 13, 0), 88, "workstation 1"), had(dec(26, 9, 30), 1, "laptop"), had(dec(26, 12, 28), 3, "laptop");
    CHECK(then(NOW, "Was reset early | Too soon for a forecast | 3% used, by computer: laptop 3 | Resets in 1 day 20 h; Your pace 3% in 3 h; Safe pace 52% a day; Last report 2 min ago"));
    // Runs out. "May", if the tank is blue: then it is less than 10 points behind
    is(CLAUDE, 24, dec(32, 12, 30), dec(26, 12, 28), "laptop"), had(dec(25, 12, 31), 0, "laptop"), had(dec(26, 12, 28), 24, "laptop");
    CHECK(then(NOW, "May run out Tuesday 16:30 | 3 days before it resets, if you keep this pace | 24% used, by computer: laptop 24 | "
               "Resets in 6 days; Your pace 24% a day; Safe pace 13% a day; Last report 2 min ago"));
    static const struct { double used; const char *begins; } ends[] = {
        {91, "Runs out Sunday 00:30 | 2 days before"},
        {86.96, "Runs out Sunday 06:30 | 1 day before"}, {73.62, "May run out Monday 07:30 | 5 hours before"},
        {71.86, "May run out Monday 11:30 | 1 hour before"}, {71.47, "May run out Monday 12:00 | Just before"}, {71.2, "Lasts until it resets | Under 1% will be left then"},
    };
    for (int i = 0; i < 6; ++i) {
        is(CLAUDE, ends[i].used, dec(28, 12, 30), NOW, "laptop"), had(NOW, ends[i].used, "laptop");
        look(NOW, false);
        CHECK(!strncmp(words(), ends[i].begins, strlen(ends[i].begins)) || says(ends[i].begins));
    }
    is(CLAUDE, 99, dec(31, 21, 40), dec(27, 21, 38), "laptop"), had(dec(27, 21, 38), 99, "laptop");
    CHECK(then(sunday, "Runs out today 22:30 | 4 days before it resets, if you keep this pace | 99% used, by computer: laptop 99 | "
               "Resets in 4 days; Your pace 33% a day; Safe pace under 1% a day; Last report 2 min ago"));
    is(CLAUDE, 10.85, dec(31, 3, 0), dec(24, 21, 0), "laptop"), had(dec(24, 21, 0), 10.85, "laptop"); // not on this Thursday
    CHECK(then(dec(24, 21, 1), "May run out next Thursday | 2 hours before it resets, if you keep this pace | 11% used, by computer: laptop 11 | "
               "Resets in 6 days 5 h; Your pace 11% in 18 h; Safe pace 14% a day; Last report 1 min ago"));
    // Lasts
    is(CLAUDE, 0, dec(31, 3, 0), dec(27, 21, 38), "laptop"), had(dec(24, 3, 10), 0, "laptop");
    CHECK(then(sunday, "Lasts until it resets | Almost nothing is used so far | Nothing used | Resets in 3 days 5 h; Your pace 0% a day; Safe pace 31% a day; Last report 2 min ago"));
    is(CLAUDE, 50, dec(27, 21, 41), dec(27, 21, 38), "laptop"), had(dec(21, 10, 0), 50, "laptop");
    CHECK(then(sunday, "Lasts until it resets | About 50% will be left then, if you keep this pace | 50% used, by computer: laptop 50 | "
               "Resets in 1 min; Your pace 7% a day; Safe pace 50% in 1 min; Last report 2 min ago"));
    // Fable's limit
    is(CLAUDE, 35, dec(31, 3, 0), dec(27, 21, 35), "laptop"), had(dec(27, 21, 35), 35, "laptop");
    one.last.fable = (limit_t){1800, dec(31, 3, 0)}, its->fable_at = dec(27, 20, 35);
    CHECK(then(sunday, "Lasts until it resets | About 35% will be left then, if you keep this pace | 35% used, by computer: laptop 35 | "
               "Resets in 3 days 5 h; Your pace 9% a day; Safe pace 20% a day; Last report 5 min ago; Fable limit 82% left"));
    one.last.fable.resets_at = dec(32, 9, 0);
    CHECK(then(sunday, "Lasts until it resets | About 35% will be left then, if you keep this pace | 35% used, by computer: laptop 35 | "
               "Resets in 3 days 5 h; Your pace 9% a day; Safe pace 20% a day; Last report 5 min ago; Fable limit 82% left; Fable resets Fri 09:00"));
    one.last.fable.resets_at = dec(31, 3, 0) + 59; // the same time, from another source
    look(sunday, false);
    CHECK(strstr(words(), "Fable limit 82% left") && !strstr(words(), "Fable resets"));
    one.last.fable.resets_at = dec(29, 9, 0);
    look(sunday, false);
    CHECK(strstr(words(), "Fable resets Tue 09:00"));
    one.last.fable.resets_at = sunday; // it is full again, but nobody has said so
    look(sunday, false);
    CHECK(!strstr(words(), "Fable"));
    one.last.fable.resets_at = dec(32, 9, 0);
    --its->fable_at; // more than an hour older than the rest
    CHECK(then(sunday, "Lasts until it resets | About 35% will be left then, if you keep this pace | 35% used, by computer: laptop 35 | "
               "Resets in 3 days 5 h; Your pace 9% a day; Safe pace 20% a day; Last report 5 min ago"));
    // More computers than lines
    is(CLAUDE, 60, dec(31, 3, 0), dec(27, 21, 38), "workstation 3");
    had(dec(24, 9, 0), 10, ""), had(dec(24, 12, 0), 25, "laptop"), had(dec(25, 12, 0), 35, "workstation 1"), had(dec(25, 15, 0), 43, "Mini PC");
    had(dec(26, 12, 0), 50, "MacBook Pro"), had(dec(26, 15, 0), 56, "workstation 2"), had(dec(27, 21, 38), 60, "workstation 3");
    look(sunday, false);
    CHECK(strstr(words(), "| 60% used, by computer: laptop 15, workstation 1 10, Mini PC 8, 3 others 17, not recorded 10 |") || says("laptop 15 ..."));
    // OpenAI's days: nothing is said about those after the last report. What was used up to the day of the first reading has one bar
    is(OPENAI, 33, dec(28, 8, 0), dec(25, 23, 0), "laptop"), had(dec(21, 18, 0), 9, "laptop"), had(dec(22, 18, 0), 20, "laptop"), had(dec(24, 18, 0), 30, "laptop"), had(dec(25, 23, 0), 33, "laptop");
    look(NOW, false);
    CHECK(strstr(words(), "| 33% used, by day: Mo 9, Tu 11, We 0, Th 10, Fr 3, Sa -, Su -, Mo - |") || says("Mo 9 ..."));
    is(OPENAI, 45, dec(30, 8, 0), dec(27, 21, 35), "laptop"), had(dec(26, 15, 0), 40, ""), had(dec(26, 20, 0), 42, "laptop"), had(dec(27, 21, 35), 45, "laptop");
    look(sunday, false);
    CHECK(strstr(words(), "| 45% used, by day: We to Sa 42, Su 3, Mo -, Tu -, We - |") || says("We to Sa 42 ..."));
}

// ---- What is true in every week ----

static uint32_t seed = 1;
static int dice(int sides) { seed = seed * 1103515245 + 12345; return (int)((seed >> 16) % (uint32_t)sides); }

static bool near_line(spot_t p, spot_t a, spot_t b, double distance) // from the middle of the line's width
{
    const double dx = b.x - a.x, dy = b.y - a.y, length2 = dx * dx + dy * dy;
    double t = length2 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const double ex = p.x - a.x - t * dx, ey = p.y - a.y - t * dy;
    return ex * ex + ey * ey < distance * distance;
}

static int charts, lost[LABELS], wanted[LABELS]; // how often a label found no place

static void check_labels(void) // looks at each pixel of a label. place_labels() works with lines instead
{
    static const struct { int above, below, letter; } fonts[LABELS] = {[LABEL_BLANK] = {15, 29, 10}, [LABEL_END] = {18, 0, 12}, [LABEL_TIME] = {17, 0, 9}};
    const char *const texts[LABELS] = {[LABEL_BLANK] = d.blank.text + strcspn(d.blank.text, "\n"), [LABEL_END] = d.end_text, [LABEL_TIME] = "time left"};
    int widths[LABELS];
    spot_t at[LABELS];
    for (int i = 0; i < LABELS; ++i) widths[i] = fonts[i].letter * (int)strlen(texts[i]);
    place_labels(&d, widths, at);
    const bool blank = at[LABEL_BLANK].y != NOWHERE;
    for (int i = 0; i < LABELS; ++i) {
        wanted[i] += texts[i][0] != 0;
        if (at[i].y == NOWHERE) { lost[i] += texts[i][0] != 0; continue; }
        const int top = at[i].y - fonts[i].above, bottom = at[i].y + fonts[i].below, right = at[i].x + widths[i];
        CHECK(texts[i][0] && at[i].x >= 0 && right <= CHART_W && top >= -8 && bottom <= CHART_H - 6);
        for (int x = at[i].x; x <= right; x += 2)
            for (int y = top; y <= bottom; y += 2) {
                const spot_t p = {(int16_t)x, (int16_t)y};
                bool touches = near_line(p, (spot_t){0, 0}, (spot_t){CHART_W, CHART_H}, 2);
                for (int k = 1; k < d.spots; ++k) touches = touches || near_line(p, d.level[k - 1], d.level[k], 3);
                if (d.dot.x) touches = touches || near_line(p, d.dot, d.dot, 12);
                if (d.end.x) touches = touches || near_line(p, d.dot, d.end, 2) || near_line(p, d.end, d.end, 10);
                if (blank) touches = touches || abs(x - d.blank.from) < 4 || abs(x - d.blank.to) < 4;
                if (touches) { CHECK(!"a label touches a line"); return; }
            }
        for (int k = 0; k < i; ++k)
            CHECK(at[k].y == NOWHERE || at[k].x + widths[k] < at[i].x || right < at[k].x || at[k].y + fonts[k].below < top || bottom < at[k].y - fonts[k].above);
    }
    if (blank) CHECK(at[LABEL_BLANK].x > d.blank.from && at[LABEL_BLANK].x + widths[LABEL_BLANK] < d.blank.to);
    ++charts;
}

static bool makes_sense(const account_t *a, int64_t now)
{
    const int before = failures;
    static details_t again;
    const int used = (a->last.weekly.used + 50) / 100;
    memset(&again, 0xAA, sizeof(again));
    copy_week(&h, a, &copy);
    details_of(&again, a, &copy, now, &bar, false, until);
    CHECK(!memcmp(&again, &d, sizeof(d))); // the screen compares all bytes
    CHECK(d.title[0] && d.headline[0] && d.explanation[0]);
    if (d.chart) {
        CHECK(d.dot.x && d.spots <= MOST_SPOTS && !d.spots == a->not_started); // no week in this test is over
        for (int i = 0; i < d.spots; ++i) {
            CHECK(d.level[i].x >= (i ? d.level[i - 1].x : 0) && d.level[i].x <= CHART_W);
            CHECK(d.level[i].y >= 0 && d.level[i].y <= CHART_H);
        }
        int parts = 0, sum = 0;
        for (; parts < MOST_PARTS && d.parts[parts].name[0]; ++parts) {
            const int percent = d.parts[parts].percent;
            if (percent > 0) sum += percent;
            CHECK(d.by_day || percent > 0);
        }
        if (login_ends(until, now)) CHECK(!parts && d.login[0] && !strcmp(d.used, "Login on your server"));
        else {
            CHECK(!parts == !used && d.together <= parts && (!d.together || d.parts[0].percent) && !d.login[0]);
            CHECK(sum == used); // acceptance test 15
        }
        static int turn;
        if (++turn % 20 == 0) check_labels(); // it takes much longer than the rest
    }
    CHECK(!d.end.x == !d.end_text[0] && !d.blank.to == !d.blank.text[0] && d.blank.from <= d.blank.to && d.blank.to <= CHART_W);
    if (d.end.x) {
        CHECK(d.end.x >= d.dot.x && d.end.x <= CHART_W - 7 && d.end.y >= d.dot.y && d.end.y <= CHART_H);
        CHECK((d.end.y == CHART_H) == !!strstr(d.headline, " out ") || d.end.x == CHART_W - 7); // "Runs out ..." or "May run out ..."
    }
    for (int i = 0; i < MOST_FACTS; ++i) CHECK(!d.facts[i].name[0] == !d.facts[i].value[0]);
    return failures == before;
}

static void test_random_weeks(void)
{
    static const char *const names[] = {"laptop", "macbook", "mini-pc", "workstation 1", "workstation 2", "workstation 3", "another one", "the eighth"};
    for (int life = 0; life < 1500; ++life) {
        begin();
        seed = (uint32_t)life * 7919 + 1;
        const provider_t provider = dice(3) ? CLAUDE : OPENAI;
        const int64_t resets_at = THU_22 + dice(7 * 24) * HOUR, start = resets_at - WEEK;
        const int computers = 1 + dice(8), hurry = 1 + dice(12), rest = 1 + dice(300);
        int64_t now = start + (dice(2) ? -HOUR : dice(6 * 24) * HOUR); // the panel saw the week begin, or it did not
        double used = now < start ? 0 : dice(60);
        while (now < resets_at) {
            const bool drops = provider == OPENAI ? !dice(20) : !dice(60);
            if (now >= start) used = drops ? (provider == OPENAI && dice(3) ? used - 1 : 0) : used + dice(hurry) * dice(2);
            used = used < 0 ? 0 : used > 100 ? 100 : used;
            take(provider, "x", used, now < start ? start : resets_at, names[dice(computers)], dice(3), now);
            const account_t *const a = find_account(&panel, provider, "x");
            const int64_t later = now + dice(2) * dice(90) * MINUTE;
            if (a && now >= start && later < resets_at) {
                until = provider == CLAUDE && !dice(3) ? later + (dice(8 * 24) - 24) * HOUR : 0;
                show(provider, "x", later, false);
                if (!makes_sense(a, later)) { printf("life %d, %d h before the reset: %s\n", life, (int)((resets_at - later) / HOUR), words()); return; }
            }
            now += (1 + dice(rest)) * 3 * MINUTE;
        }
    }
    until = 0;
}

// Berlin, where the clock goes forward at 02:00 or back at 03:00 on a Sunday, and the Azores, where it is at 00:00 or 01:00: there
// one Sunday begins at 01:00, and another one has 00:00 twice
static void test_summer_time(void)
{
    static const struct { time_t at; int before, after; } changes[] = {{1806195600, 1, 2}, {1792890000, 2, 1}, {1806195600, -1, 0}, {1792890000, 0, -1}}; // 28 March 2027, 25 October 2026
    for (int i = 0; i < 4; ++i) {
        changed_at = changes[i].at, hours = changes[i].before, hours_later = changes[i].after;
        for (int64_t at = changed_at - 3 * DAY; at < changed_at + 3 * DAY; at += 613) {
            const int64_t begun = midnight(at);
            const struct tm t = here(begun), next = here(day_after(begun, 1)), now = here(at);
            CHECK(t.tm_mday == now.tm_mday && begun <= at && at - begun < 25 * HOUR && here(begun - 1).tm_mday != t.tm_mday); // its first second
            CHECK(next.tm_wday == (now.tm_wday + 1) % 7 && here(day_after(begun, 1) - 1).tm_wday == now.tm_wday && same_day(at, begun) && !same_day(at, day_after(begun, 1)));
            const int64_t safe = safe_day(at); // a login that can end now was sure to live on this whole day
            CHECK(midnight(safe) == safe && day_after(safe, 1) == begun && at - safe <= 2 * DAY + HOUR);
        }
        for (int end = 0; end < 7 * 24; end += 5) { // OpenAI's days, in weeks that begin at any hour of these days
            begin();
            const int64_t start = changed_at - WEEK + end * HOUR + 100, stop = start + WEEK;
            for (int h = 0; h <= 6 * 24; h += 3) take(OPENAI, "o", 1 + h * 60 / 144, stop, "laptop", true, start + h * HOUR);
            show(OPENAI, "o", start + 6 * DAY, false);
            int sum = 0, days = 0;
            for (int k = 0; k < MOST_PARTS && d.parts[k].name[0]; ++k) if (d.parts[k].percent >= 0) sum += d.parts[k].percent, ++days;
            CHECK(sum == 61 && days >= 6 && d.parts[days - 1].today); // six days of 24 hours can end on the sixth day
            for (int k = 1; k < 8 && d.days[k].name[0]; ++k) CHECK(strcmp(d.days[k].name, d.days[k - 1].name) && d.days[k].x > d.days[k - 1].x);
        }
    }
    hours = hours_later = 7;
}

static void test_name(void) // that the owner has given
{
    begin();
    report_t r = {.provider = CLAUDE, .code = "a", .plan = "Ultra", .email = "work@example.com", .computer = "laptop", .weekly = {1000, THU_22}, .banked_resets = -1};
    CHECK(take_report(&panel, &r, NOW) == TAKEN);
    show(CLAUDE, "a", NOW, false);
    CHECK(!strcmp(d.title, "work@example.com") && !strcmp(d.plan, "Ultra"));
    name_account(&panel.list[0], "Studio");
    show(CLAUDE, "a", NOW, false);
    CHECK(!strcmp(d.title, "Studio") && !strcmp(d.plan, "Ultra, work@example.com"));
}

static void test_design(void) // the PRD's example, and what tools/test_details.py expects on the board
{
    begin();
    replay(CLAUDE, "a", THU_22, A);
    replay(CLAUDE, "b", MON_09, B);
    replay(OPENAI, "o", WED_08, O);
    show(CLAUDE, "a", NOW, false);
    CHECK(says("Runs out Monday 11:30 | 3 days before it resets, if you keep this pace | 45% used, by computer: MacBook Pro 21, Workstation 1 15, Windows laptop 9 | "
               "Resets in 5 days 9 h; Your pace 28% a day; Safe pace 10% a day; Last report just now"));
    CHECK(d.end.x == 342 && d.end.y == CHART_H && !strcmp(d.end_text, "Mon 11:30") && d.dot.x == 154 && !d.blank.to);
    show(CLAUDE, "b", NOW, false);
    CHECK(says("Lasts until it resets | About 62% will be left then, if you keep this pace | 28% used, by computer: Mini PC 17, Workstation 3 11 | "
               "Resets in 1 day 20 h; Your pace 5% a day; Safe pace 39% a day; Last report just now"));
    CHECK(d.end.x == CHART_W - 7 && d.end.y == 64 && !strcmp(d.end_text, "62% left"));
    show(OPENAI, "o", NOW, false);
    CHECK(says("Lasts until it resets | About 19% will be left then, if you keep this pace | 37% used, by day: We 10, Th 11, Fr 10, Sa 6, Su -, Mo -, Tu -, We - | "
               "Resets in 3 days 19 h; Your pace 12% a day; Safe pace 17% a day; Last report just now"));
}

int main(void)
{
    test_chart();
    test_split();
    test_words();
    test_login();
    test_design();
    test_summer_time();
    test_name();
    test_random_weeks();
    CHECK(lost[LABEL_BLANK] * 2 < wanted[LABEL_BLANK] && lost[LABEL_END] * 3 < wanted[LABEL_END] && lost[LABEL_TIME] * 40 < wanted[LABEL_TIME]);
    printf("%d charts. No room: %d of %d notes about a blank part, %d of %d words at the end, %d of %d \"time left\"\n", charts,
           lost[LABEL_BLANK], wanted[LABEL_BLANK], lost[LABEL_END], wanted[LABEL_END], lost[LABEL_TIME], wanted[LABEL_TIME]);
    printf("account details: %s\n", failures ? "FAILED" : "all right");
    return failures != 0;
}
