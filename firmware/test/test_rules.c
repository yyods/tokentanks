// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// Bangkok, whatever the time zone of this computer
static struct tm *localtime_r(const time_t *t, struct tm *out)
{
    const time_t there = *t + 7 * 3600;
    *out = *gmtime(&there);
    return out;
}
#include "../main/rules.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

// Saturday 26 December 2026, 12:30 in Bangkok, as in the PRD's example (6.1)
static const int64_t NOW = 1798263000;
static const int64_t THU_22 = 1798729200, MON_09 = 1798423200, TUE_14 = 1798527600, WED_08 = 1798592400;

static accounts_t panel;

static report_t claude(const char *code, double used, int64_t resets_at)
{
    report_t r = {.provider = CLAUDE, .computer = "laptop", .weekly = {(int)(used * 100 + 0.5), resets_at}, .banked_resets = -1};
    strcpy(r.code, code);
    return r;
}

static report_t live(report_t r) { r.live = true; return r; }

static report_t openai(double used, int64_t resets_at)
{
    report_t r = live(claude("o", used, resets_at));
    r.provider = OPENAI;
    return r;
}

static result_t take(report_t r, int64_t now) { return take_report(&panel, &r, now); }

static int64_t until; // from when on the login on the owner's server can end

static void begin(void) { panel = (accounts_t){0}, until = 0; }

static tank_t tank(const char *code, int64_t now)
{
    for (int i = 0; i < panel.count; ++i) if (!strcmp(panel.list[i].last.code, code)) return tank_of(&panel.list[i], now, false, until);
    return (tank_t){.level = -1};
}

static int left(const char *code) { return tank(code, NOW).level; }

static bool says(tank_t t, const char *name, const char *number, const char *first, const char *second)
{
    if (!strcmp(t.name, name) && !strcmp(t.number, number) && !strcmp(t.first, first) && !strcmp(t.second, second)) return true;
    printf("it says \"%s\" \"%s\" \"%s\" \"%s\"\n", t.name, t.number, t.first, t.second);
    return false;
}

static void test_one_week(void) // D-2, acceptance tests 5 and 6
{
    begin();
    CHECK(take(claude("a", 40, THU_22), NOW) == TAKEN && left("a") == 60);
    CHECK(take(claude("a", 35, THU_22), NOW) == TAKEN && left("a") == 60);       // an idle session on another computer
    CHECK(take(live(claude("a", 38, THU_22)), NOW) == TAKEN && left("a") == 60); // the status line and /usage can differ a little
    CHECK(take(live(claude("a", 37.01, THU_22)), NOW) == TAKEN && left("a") == 60);
    CHECK(take(live(claude("a", 37, THU_22)), NOW) == TAKEN && left("a") == 63); // 3 points lower: reset early
    CHECK(take(live(claude("a", 0, THU_22)), NOW) == TAKEN && left("a") == 100);
    CHECK(take(claude("a", 2, THU_22), NOW) == TAKEN && left("a") == 98);

    begin(); // another week
    CHECK(take(claude("a", 90, THU_22), NOW) == TAKEN);
    CHECK(take(claude("a", 95, THU_22 - WEEK), NOW) == OLD && left("a") == 10);  // a week that is over
    CHECK(take(claude("a", 2, THU_22 + WEEK), THU_22 + 60) == TAKEN);
    CHECK(tank("a", THU_22 + 60).level == 98);
    CHECK(take(claude("a", 95, THU_22), THU_22 - 60) == OLD);                    // an earlier one, even if it is not over
    CHECK(tank("a", THU_22 + 60).level == 98);
    begin();
    CHECK(take(claude("a", 90, NOW), NOW) == OLD && panel.count == 0);           // over at this moment
    CHECK(take(claude("a", 90, NOW + 1), NOW) == TAKEN && panel.count == 1);
}

static void test_same_week(void) // D-4
{
    static const struct { int64_t apart; bool same; } times[] = { // as in the reporter's TestSameTimeOfWeek
        {0, true}, {300, true}, {-300, true}, {301, false}, {-301, false}, {WEEK, true}, {-5 * WEEK, true}, {WEEK + 299, true},
        {WEEK - 299, true}, {3 * WEEK - 301, false}, {DAY, false}, {WEEK / 2, false},
    };
    for (size_t i = 0; i < sizeof(times) / sizeof(times[0]); ++i) {
        CHECK(same_time_of_week(THU_22 + times[i].apart, THU_22) == times[i].same);
        CHECK(same_time_of_week(THU_22, THU_22 + times[i].apart) == times[i].same);
    }
    for (int apart = -300; apart <= 300; apart += 100) {
        begin();
        take(claude("a", 40, THU_22), NOW);
        CHECK(take(claude("a", 35, THU_22 + apart), NOW) == TAKEN && left("a") == 60);
        CHECK(take(claude("a", 41, THU_22 + apart), NOW) == TAKEN && left("a") == 59);
        CHECK(panel.list[0].last.weekly.resets_at == THU_22); // small steps must not add up to another week
        CHECK(take(claude("a", 1, THU_22 + WEEK + apart), NOW + DAY * 6) == TAKEN && tank("a", NOW + DAY * 6).level == 99);
    }
}

static void test_openai(void) // D-3, and a week that has not started
{
    begin();
    CHECK(take(openai(40, WED_08), NOW) == TAKEN && left("o") == 60);
    CHECK(take(openai(39, WED_08), NOW) == TAKEN && left("o") == 61);            // the newest counts
    CHECK(take(openai(5, WED_08 - DAY), NOW) == TAKEN && left("o") == 95);       // whatever its week
    CHECK(take(openai(5, NOW), NOW) == OLD);
    static const struct { double used; int64_t away; bool started; } cases[] = {
        {0, WEEK, false}, {0, WEEK - 300, false}, {0, WEEK - 301, true}, {0.01, WEEK, true}, {1, WEEK, true}, {0, DAY, true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        begin();
        CHECK(take(openai(cases[i].used, NOW + cases[i].away), NOW) == TAKEN);
        const tank_t t = tank("o", NOW);
        if (cases[i].started) CHECK(!strcmp(t.first, "resets"));
        else CHECK(says(t, "OpenAI", "100", "starts", "on first use") && t.line == 10000 && t.look == TANK_BLUE && !t.small);
    }
    // It was decided when the report arrived, and stays so
    begin();
    take(openai(0, NOW + WEEK), NOW);
    CHECK(tank("o", NOW + 59 * MINUTE).line == 10000 && tank("o", NOW + 59 * MINUTE).look == TANK_BLUE);
    CHECK(says(tank("o", NOW + HOUR), "OpenAI", "100", "as of 12:30", "starts on first use"));
    CHECK(tank("o", NOW + 8 * DAY).look == TANK_GRAY && !tank("o", NOW + 8 * DAY).reset);
    // Claude's week ends at a fixed time, also when it has just begun
    begin();
    take(live(claude("a", 0, NOW + WEEK)), NOW);
    CHECK(says(tank("a", NOW), "Claude A", "100", "resets", "Sat 12:30"));
}

static void test_labels(void) // 6.1
{
    static const char longest[] = "somebody.with.a.long.name.1234567890@aaaaadepartment.example.com";
    static const struct { provider_t provider; const char *email, *name, *more; } cases[] = {
        {CLAUDE, "work@example.com", "work", "@example.com"}, {CLAUDE, "a@b@example.com", "a@b", "@example.com"}, {CLAUDE, longest, "somebody.with.a.long.name.1234567890", longest + 36},
        {CLAUDE, "", "Claude A", ""}, {CLAUDE, "@example.com", "Claude A", ""}, {CLAUDE, "nothing", "Claude A", ""},
        {OPENAI, "work@example.com", "OpenAI", "work"}, {OPENAI, "", "OpenAI", ""}, {OPENAI, "nothing", "OpenAI", ""},
    };
    CHECK(sizeof(longest) == sizeof(((report_t *)0)->email));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        begin();
        report_t r = cases[i].provider == CLAUDE ? claude("a", 10, THU_22) : openai(10, THU_22);
        strcpy(r.email, cases[i].email);
        CHECK(take(r, NOW) == TAKEN);
        const tank_t t = tank_of(panel.list, NOW, false, 0);
        if (strcmp(t.name, cases[i].name) || strcmp(t.more, cases[i].more)) ++failures, printf("%s is labelled \"%s\" \"%s\"\n", r.email, t.name, t.more);
    }

    // A report without an address, for example from a computer that still has an older reporter
    begin();
    report_t r = claude("a", 10, THU_22);
    strcpy(r.email, "work@example.com");
    CHECK(take(r, NOW) == TAKEN && take(claude("a", 11, THU_22), NOW) == TAKEN && !strcmp(tank_of(panel.list, NOW, false, 0).name, "work"));
    strcpy(r.email, "home@example.com"); // the owner has changed it at Anthropic
    CHECK(take(r, NOW) == TAKEN && !strcmp(tank_of(panel.list, NOW, false, 0).name, "home"));
}

static void test_places(void) // D-5
{
    begin();
    CHECK(take(openai(10, WED_08), NOW) == TAKEN);
    CHECK(take(claude("a", 10, THU_22), NOW) == TAKEN);
    CHECK(take(claude("b", 10, MON_09), NOW) == TAKEN);
    CHECK(panel.count == 3 && !strcmp(panel.list[0].last.code, "a") && !strcmp(panel.list[1].last.code, "b") && panel.list[2].last.provider == OPENAI);
    CHECK(!strcmp(tank("a", NOW).name, "Claude A") && !strcmp(tank("b", NOW).name, "Claude B") && !strcmp(tank("o", NOW).name, "OpenAI"));
    CHECK(take(claude("o", 10, TUE_14), NOW) == TAKEN && panel.count == 4); // the same code from the other provider
    CHECK(!strcmp(tank_of(&panel.list[2], NOW, false, 0).name, "Claude C") && panel.list[3].last.provider == OPENAI);
    const accounts_t full = panel;
    CHECK(take(claude("e", 10, NOW + DAY), NOW) == FULL && !memcmp(&full, &panel, sizeof(full)));
    CHECK(take(claude("a", 11, THU_22), NOW) == TAKEN && left("a") == 89);
    begin();
    report_t second = openai(10, WED_08);
    strcpy(second.code, "p");
    take(openai(20, WED_08), NOW);
    take(second, NOW);
    CHECK(!strcmp(tank("o", NOW).name, "OpenAI") && !strcmp(tank("p", NOW).name, "OpenAI B"));
    strcpy(second.email, "new@example.com"); // that tells them apart, or the first one was removed
    take(second, NOW);
    CHECK(!strcmp(tank("p", NOW).name, "OpenAI") && !strcmp(tank("p", NOW).more, "new"));
}

static void test_fit(void) // D-8, acceptance test 21
{
    begin();
    take(claude("a", 40, THU_22), NOW);
    take(claude("b", 20, MON_09), NOW);
    take(openai(30, TUE_14), NOW);
    accounts_t before = panel;
    CHECK(take(claude("a", 90, MON_09), NOW) == MISFIT);             // b's numbers under a's name
    CHECK(take(live(claude("a", 90, MON_09 + WEEK)), NOW) == MISFIT);
    CHECK(take(claude("b", 90, THU_22 + 300), NOW) == MISFIT);
    CHECK(take(claude("a", 90, WED_08), NOW) == MISFIT);             // of an account that the panel has never seen
    CHECK(take(claude("a", 90, TUE_14), NOW) == MISFIT);             // OpenAI's time says nothing
    CHECK(!memcmp(&before, &panel, sizeof(before)));
    CHECK(take(openai(31, THU_22), NOW) == TAKEN);                   // OpenAI has no fixed time

    // a's week is over: a time that nobody has is a's new one, but b's stays b's
    CHECK(take(claude("a", 90, MON_09 + WEEK), THU_22 + 60) == MISFIT);
    CHECK(take(claude("a", 7, WED_08 + WEEK), THU_22 - 1) == MISFIT);
    CHECK(take(claude("a", 7, WED_08 + WEEK), THU_22) == TAKEN && tank("a", THU_22).level == 93);

    // The first report for a came with b's numbers. As soon as b appears, a's own numbers are believed
    begin();
    take(claude("a", 90, MON_09), NOW);
    CHECK(take(claude("a", 40, THU_22), NOW) == MISFIT);
    CHECK(take(claude("b", 91, MON_09), NOW) == TAKEN);
    CHECK(take(claude("a", 40, THU_22), NOW) == TAKEN && left("a") == 60 && left("b") == 9);
    CHECK(take(claude("a", 92, MON_09), NOW) == MISFIT && left("a") == 60);
    begin(); // the same with a time that is earlier than the wrong one
    take(claude("a", 90, THU_22), NOW);
    take(claude("b", 91, THU_22), NOW);
    CHECK(take(claude("a", 40, MON_09), NOW) == TAKEN && left("a") == 60);

    begin(); // the other limits came under the wrong name too
    report_t mixed_up = live(claude("a", 90, MON_09));
    mixed_up.five_hour = mixed_up.fable = (limit_t){9900, MON_09};
    take(mixed_up, NOW);
    take(claude("b", 90, MON_09), NOW);
    take(claude("a", 40, THU_22), NOW);
    CHECK(left("a") == 60 && !panel.list[0].last.fable.resets_at && !panel.list[0].last.five_hour.resets_at);

    // Two accounts that really reset at the same time
    begin();
    take(claude("a", 10, THU_22), NOW);
    CHECK(take(claude("b", 20, THU_22), NOW) == TAKEN && panel.count == 2);
    CHECK(take(claude("a", 11, THU_22), NOW) == TAKEN && take(claude("b", 21, THU_22), NOW) == TAKEN && left("a") == 89 && left("b") == 79);

    // Learned the wrong way round. That ends a week after the last wrong report
    begin();
    take(claude("a", 90, MON_09), NOW);
    take(claude("b", 40, THU_22), NOW);
    const int64_t later = MON_09 + 8 * DAY;
    CHECK(take(claude("a", 41, THU_22 + WEEK), later) == MISFIT);
    CHECK(take(claude("b", 91, MON_09 + 2 * WEEK), later) == TAKEN);
    CHECK(take(claude("a", 41, THU_22 + WEEK), later) == TAKEN && tank("a", later).level == 59 && tank("b", later).level == 9);

    // "Clear this week" (6.4) also forgets the time
    begin();
    take(claude("a", 40, THU_22), NOW);
    CHECK(!clear_week(&panel, "b") && clear_week(&panel, "a"));
    CHECK(says(tank("a", NOW), "Claude A", "–", "waiting for", "the next report") && tank("a", NOW).look == TANK_OUTLINE && !tank("a", NOW).reset && !tank("a", NOW).free);
    CHECK(take(claude("a", 5, MON_09), NOW) == TAKEN && left("a") == 95);
}

static void test_looks(void) // 6.2, acceptance tests 7 and 8
{
    begin(); // the example in 6.1
    take(claude("a", 45, THU_22), NOW);
    take(claude("b", 28, MON_09), NOW);
    take(claude("c", 94, TUE_14), NOW);
    take(openai(37, WED_08), NOW);
    CHECK(says(tank("a", NOW), "Claude A", "55", "resets", "Thu 22:00") && tank("a", NOW).look == TANK_AMBER && tank("a", NOW).line == 7708);
    CHECK(says(tank("b", NOW), "Claude B", "72", "resets", "Mon 09:00") && tank("b", NOW).look == TANK_BLUE && tank("b", NOW).line == 2648);
    CHECK(says(tank("c", NOW), "Claude C", "6", "resets", "Tue 14:00") && tank("c", NOW).look == TANK_RED && tank("c", NOW).line == 4375);
    CHECK(says(tank("o", NOW), "OpenAI", "63", "resets", "Wed 08:00") && tank("o", NOW).look == TANK_BLUE && tank("o", NOW).line == 5446);
    CHECK(!tank("a", NOW).small && tank("a", NOW).level == 55);

    // 7 days are 604800 s, so a hundredth of a percent is 60.48 s
    static const struct { double used; int64_t away; int look; } cases[] = {
        {90, 60, TANK_RED}, {89.5, 60, TANK_RED}, {89.49, 60, TANK_BLUE}, {100, WEEK, TANK_RED}, {90, WEEK, TANK_RED},
        {45, WEEK * 30 / 100, TANK_BLUE}, {45, WEEK * 65 / 100, TANK_BLUE}, {45, WEEK * 65 / 100 + 61, TANK_AMBER},
        {89, WEEK * 21 / 100, TANK_BLUE}, {89, WEEK * 22 / 100, TANK_AMBER}, {0, WEEK, TANK_BLUE}, {11, WEEK, TANK_AMBER}, {10, WEEK, TANK_BLUE},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        begin();
        take(claude("a", cases[i].used, NOW + cases[i].away), NOW);
        const tank_t t = tank("a", NOW);
        if (t.look != (typeof(t.look))cases[i].look) printf("%g%% used, line at %d\n", cases[i].used, t.line);
        CHECK(t.look == (typeof(t.look))cases[i].look);
    }

    static const struct { double used; int left; } rounded[] = { // like left() in the reporter
        {0, 100}, {0.49, 100}, {0.5, 99}, {28.99, 71}, {45.5, 54}, {99.49, 1}, {99.5, 0}, {100, 0},
    };
    for (size_t i = 0; i < sizeof(rounded) / sizeof(rounded[0]); ++i) {
        begin();
        take(claude("a", rounded[i].used, THU_22), NOW);
        char number[8];
        snprintf(number, sizeof(number), "%d", rounded[i].left);
        CHECK(left("a") == rounded[i].left && !strcmp(tank("a", NOW).number, number));
    }

    begin(); // the reset comes, and no report
    take(claude("a", 45, THU_22), THU_22 - 10);
    CHECK(tank("a", THU_22 - 1).look != TANK_OUTLINE && tank("a", THU_22 - 1).line == 0 && !strcmp(tank("a", THU_22 - 1).second, "today 22:00"));
    tank_t t = tank("a", THU_22);
    CHECK(t.look == TANK_OUTLINE && t.reset && t.line == -1 && says(t, "Claude A", "–", "reset", "today 22:00"));
    CHECK(says(tank("a", THU_22 + 2 * HOUR), "Claude A", "–", "reset", "Thu 22:00"));
    CHECK(says(tank("a", THU_22 + 9 * DAY), "Claude A", "–", "reset", "31 Dec"));
    take(live(claude("a", 0, THU_22 + WEEK)), THU_22 + 300);
    CHECK(says(tank("a", THU_22 + 300), "Claude A", "100", "resets", "Thu 22:00") && tank("a", THU_22 + 300).look == TANK_BLUE);

    t = tank_of(NULL, NOW, false, NOW);
    CHECK(says(t, "Free", "", "tap to add", "") && t.look == TANK_OUTLINE && t.free && !t.reset);
}

static void test_five_hours(void) // 6.2, rule 4
{
    begin();
    report_t r = claude("a", 40, THU_22);
    r.five_hour = (limit_t){6500, NOW + 6 * HOUR / 4};
    take(r, NOW);
    CHECK(says(tank("a", NOW), "Claude A", "35", "5-hour limit", "resets 14:00") && tank("a", NOW).line == 3000 && tank("a", NOW).look == TANK_BLUE);
    CHECK(says(tank("a", NOW + 80 * MINUTE), "Claude A", "35", "as of 12:30", "5-hour limit, 14:00"));
    CHECK(says(tank("a", NOW + 90 * MINUTE), "Claude A", "60", "as of 12:30", "resets Thu 22:00")); // it has ended
    r.five_hour.used = 4000;
    begin();
    take(r, NOW);
    CHECK(says(tank("a", NOW), "Claude A", "60", "resets", "Thu 22:00")); // the weekly limit has no more left
    take(claude("a", 41, THU_22), NOW); // Claude Code can leave it out
    CHECK(panel.list[0].last.five_hour.used == 4000);
    r.five_hour = (limit_t){3000, NOW + 6 * HOUR};
    take(r, NOW + 2 * HOUR);
    CHECK(panel.list[0].last.five_hour.used == 3000);
}

static void test_trust(void) // U-6 and U-7
{
    begin();
    take(claude("a", 45, THU_22), NOW);
    CHECK(!strcmp(tank("a", NOW + 21 * MINUTE - 1).first, "resets") && !tank("a", NOW + 21 * MINUTE - 1).small); // one round of the reporter is missing
    tank_t t = tank("a", NOW + 21 * MINUTE);
    CHECK(says(t, "Claude A", "55", "as of 12:30", "resets Thu 22:00") && t.small && t.look == TANK_AMBER);
    CHECK(tank("a", NOW + HOUR - 1).look == TANK_AMBER);
    t = tank("a", NOW + HOUR);
    CHECK(says(t, "Claude A", "55", "as of 12:30", "resets Thu 22:00") && t.small && t.look == TANK_GRAY && t.level == 55 && t.line == 7648);
    CHECK(says(tank("a", NOW + 11 * HOUR + 1799), "Claude A", "55", "as of 12:30", "resets Thu 22:00")); // up to midnight
    CHECK(says(tank("a", NOW + 11 * HOUR + 1800), "Claude A", "55", "as of Sat 12:30", "resets Thu 22:00"));
    t = tank_of(&panel.list[0], NOW, true, 0); // no network
    CHECK(says(t, "Claude A", "55", "resets", "Thu 22:00") && t.look == TANK_GRAY && t.line == 7708);
    t = tank("a", 0); // after a power cut, until the panel knows the time
    CHECK(says(t, "Claude A", "55", "resets", "Thu 22:00") && t.look == TANK_GRAY && t.line == -1);
    CHECK(take(claude("a", 44, THU_22), NOW + 2 * HOUR) == TAKEN && !strcmp(tank("a", NOW + 2 * HOUR).first, "resets")); // any report counts
    begin();
    take(openai(0, NOW + WEEK), NOW);
    CHECK(tank_of(&panel.list[0], 0, false, 0).look == TANK_GRAY);
}

// A login on the owner's server that can end on Monday, 28 December at 17:37
static void test_login(void) // U-13
{
    const int64_t ENDS = NOW + 2 * DAY + 5 * HOUR + 7 * MINUTE, FRIDAY = NOW - DAY - 12 * HOUR - 30 * MINUTE, SUNDAY = FRIDAY + 2 * DAY;
    begin();
    take(claude("a", 45, THU_22), FRIDAY - 60);
    until = ENDS;
    CHECK(safe_day(ENDS) == SUNDAY && safe_day(SUNDAY + DAY) == SUNDAY && safe_day(SUNDAY + DAY - 1) == SUNDAY - DAY);
    tank_t t = tank("a", FRIDAY - 1);
    CHECK(says(t, "Claude A", "55", "resets", "Thu 22:00") && !t.small);
    t = tank("a", FRIDAY);
    CHECK(says(t, "Claude A", "55", "resets Thu 22:00", "sign in by Sun") && t.small && t.look == TANK_AMBER && t.level == 55);
    CHECK(says(tank("a", FRIDAY + 20 * MINUTE), "Claude A", "55", "as of Thu 23:59", "sign in by Sun"));
    take(claude("a", 46, THU_22), SUNDAY - 60);
    CHECK(says(tank("a", SUNDAY - 1), "Claude A", "54", "resets Thu 22:00", "sign in by Sun"));
    CHECK(says(tank("a", SUNDAY), "Claude A", "54", "resets Thu 22:00", "sign in today"));
    take(claude("a", 47, THU_22), ENDS - 60);
    CHECK(says(tank("a", ENDS - 1), "Claude A", "53", "resets Thu 22:00", "sign in today"));
    CHECK(says(tank("a", ENDS), "Claude A", "53", "resets Thu 22:00", "sign in again"));
    t = tank("a", ENDS + HOUR); // now it has probably ended
    CHECK(says(t, "Claude A", "53", "as of 17:36", "sign in again") && t.look == TANK_GRAY && t.small);
    t = tank("a", THU_22);
    CHECK(says(t, "Claude A", "–", "reset today 22:00", "sign in again") && t.look == TANK_OUTLINE && t.reset && t.small);
    CHECK(says(tank("a", THU_22 + 9 * DAY), "Claude A", "–", "reset 31 Dec", "sign in again"));
    // The panel does not know the time, or nobody has said when the login ends, or it is not of this account
    CHECK(says(tank("a", 0), "Claude A", "53", "resets", "Thu 22:00"));
    until = 0;
    CHECK(says(tank("a", ENDS), "Claude A", "53", "resets", "Thu 22:00") && !login_ends(0, ENDS));
    until = ENDS + 28 * DAY; // the owner has signed in again
    CHECK(says(tank("a", ENDS), "Claude A", "53", "resets", "Thu 22:00"));
    until = ENDS;
    CHECK(clear_week(&panel, "a") && says(tank("a", FRIDAY - 1), "Claude A", "–", "waiting for", "the next report") && tank("a", FRIDAY - 1).small);
    CHECK(says(tank("a", ENDS), "Claude A", "–", "no number yet", "sign in again") && tank("a", ENDS).small);
    begin();
    report_t r = claude("a", 40, THU_22);
    r.five_hour = (limit_t){6500, NOW + 6 * HOUR / 4};
    take(r, NOW);
    until = NOW + 2 * DAY;
    CHECK(says(tank("a", NOW), "Claude A", "35", "5-hour limit, 14:00", "sign in by Sun"));
}

static void test_other_fields(void)
{
    begin();
    report_t r = live(claude("a", 45, THU_22));
    r.fable = (limit_t){1000, THU_22};
    strcpy(r.computer, "desk");
    take(r, NOW);
    take(claude("a", 46, THU_22), NOW + 5); // from the status line, which does not know Fable's limit
    CHECK(panel.list[0].last.fable.used == 1000 && !strcmp(panel.list[0].last.computer, "laptop") && panel.list[0].reported_at == NOW + 5);
    r.fable.used = 500;
    take(r, NOW + 6);
    CHECK(panel.list[0].last.fable.used == 500);
    report_t o = openai(10, WED_08);
    o.banked_resets = 2;
    take(o, NOW);
    CHECK(panel.list[1].last.banked_resets == 2);
}

// Three accounts and six computers go through thousands of random months. Sometimes a computer gives the numbers of one
// account another name, and goes on until somebody repairs it. This test always knows whose numbers they are.
static int next(int below)
{
    static uint64_t state = 1;
    state = state * 6364136223846793005u + 1442695040888963407u;
    return (int)((state >> 33) % (unsigned)below);
}

static void test_many_lives(void)
{
    enum { CLAUDES = 3, COMPUTERS = 6 };
    static const char *const codes[CLAUDES] = {"a", "b", "c"};
    int right = 0, wrong = 0, blocked = 0, misfits = 0, crossed = 0, moved = 0;
    for (int life = 0; life < 4000 && !failures; ++life) {
        const bool all_right = life % 4 == 0, moves = life % 4 == 1; // no wrong names; one account gets a new time
        int64_t ends[CLAUDES], now = NOW;
        int used[CLAUDES] = {0}, whose[COMPUTERS][CLAUDES], shown[CLAUDES];
        for (int i = 0; i < CLAUDES; ++i) ends[i] = NOW + (10 + i * 50 + next(40)) * HOUR, shown[i] = -1;
        for (int c = 0; c < COMPUTERS; ++c)
            for (int i = 0; i < CLAUDES; ++i) whose[c][i] = !all_right && !moves && !next(3) ? next(CLAUDES) : i;
        begin();
        bool known = false;             // the panel has once had the right numbers for each account
        int64_t repaired = 0, moved_at = 0;
        const int hours = 24 * 40;
        for (int h = 0; h < hours; ++h, now += HOUR) {
            if (h == 24 * 12 && !all_right && !moves) { // somebody repairs all computers
                for (int c = 0; c < COMPUTERS; ++c) for (int i = 0; i < CLAUDES; ++i) whose[c][i] = i;
                for (int i = 0; i < CLAUDES; ++i) crossed += shown[i] >= 0 && shown[i] != i;
                repaired = now;
            }
            if (h == 24 * 9 && moves) { // to a time that no other account has: that one would never be believed
                do ends[1] += (next(100) + 1) * HOUR; while (same_time_of_week(ends[1], ends[0]) || same_time_of_week(ends[1], ends[2]));
                moved_at = now, ++moved;
            }
            for (int i = 0; i < CLAUDES; ++i) {
                if (now >= ends[i]) ends[i] += WEEK, used[i] = 0;
                if (!next(4)) used[i] += next(300);
                if (used[i] > 10000) used[i] = 10000;
            }
            for (int n = next(4); n > 0; --n) {
                const int c = next(COMPUTERS), name = next(CLAUDES), owner = whose[c][name];
                const bool is_live = next(2);
                report_t r = claude(codes[name], 0, ends[owner] + next(121) - 60);
                r.live = is_live;
                r.weekly.used = is_live || next(5) ? used[owner] : used[owner] / 2; // an idle session
                const result_t result = take(r, now);
                CHECK(result != FULL && result != OLD);
                if (result == TAKEN) {
                    CHECK(owner == name || !known); // once the panel knows all accounts, no mix-up gets through
                    right += owner == name, wrong += owner != name;
                    shown[name] = owner;
                } else {
                    CHECK(owner != name || (!all_right && (!moves || now < moved_at + WEEK)));
                    ++misfits;
                    blocked += owner == name;
                }
                if (repaired && now > repaired + 15 * DAY) CHECK(result == TAKEN && owner == name);
                if (result == TAKEN && is_live && known) {
                    const int kept = find_account(&panel, CLAUDE, codes[name])->last.weekly.used;
                    CHECK(kept >= used[name] && kept < used[name] + 300);
                }
            }
            bool all = !moves;
            for (int i = 0; i < CLAUDES; ++i) all = all && shown[i] == i;
            known = known || all;
        }
        for (int i = 0; i < CLAUDES; ++i) CHECK(shown[i] == i);
    }
    printf("random lives: %d right, %d wrong before all were known, %d right ones ignored, %d ignored, %d mixed up until the repair, %d new times\n",
           right, wrong, blocked, misfits, crossed, moved);
    CHECK(right > 1000000 && wrong > 1000 && blocked > 1000 && crossed > 100 && moved == 1000);
}

// While the time is not known, the panel has been running for as long as it has or has not had a network
static bool bar_says(int64_t now, int64_t online, const char *news)
{
    const bar_t b = bar_of(&panel, now, now ? WEEK : llabs(online), online, 0, NULL);
    const bool right = !strcmp(b.news, news) && b.no_wifi == !strncmp(news, "No Wi-Fi", 8) && b.trouble == !strncmp(news, "No ", 3);
    if (!right) printf("it says \"%s\"%s%s\n", b.news, b.trouble ? ", a trouble" : "", b.no_wifi ? " of the Wi-Fi" : "");
    return right;
}

static bool clock_says(int64_t now, const char *time, const char *date)
{
    const bar_t b = bar_of(&panel, now, 1, 1, 0, NULL);
    return !strcmp(b.time, time) && !strcmp(b.date, date);
}

static void test_dates(void) // the name of a past day is never that of today, and days have no leading zero
{
    begin();
    take(claude("a", 10, NOW + WEEK), NOW);
    CHECK(!strcmp(tank("a", NOW + 6 * DAY - 1).first, "as of Sat 12:30"));
    CHECK(!strcmp(tank("a", NOW + 6 * DAY).first, "as of 26 Dec"));
    CHECK(!strcmp(tank("a", NOW + 2 * WEEK).second, "2 Jan"));
}

static void test_bar(void) // 6.1
{
    begin();
    CHECK(clock_says(0, "--:--", ""));
    CHECK(clock_says(NOW, "12:30", "Sat 26 Dec"));
    CHECK(clock_says(NOW + 11 * HOUR + 1799, "23:59", "Sat 26 Dec"));
    CHECK(clock_says(NOW + 11 * HOUR + 1800, "00:00", "Sun 27 Dec"));
    CHECK(clock_says(NOW + WEEK, "12:30", "Sat 2 Jan"));

    // The start, with the last values from before
    CHECK(bar_says(0, -1, "Connecting to Wi-Fi"));
    CHECK(bar_says(0, -59, "Connecting to Wi-Fi"));
    CHECK(bar_says(0, -60, "No Wi-Fi for 1 min"));
    CHECK(bar_says(0, 0, "Getting the time"));
    CHECK(bar_says(0, 59, "Getting the time"));
    CHECK(bar_says(0, 60, "No time from the internet"));
    CHECK(bar_says(NOW, 60, "")); // the middle of the screen says that no report has ever arrived

    take(claude("a", 40, THU_22), NOW);
    take(claude("b", 20, MON_09), NOW - 2 * MINUTE); // not the newest, although it is the last in the list
    CHECK(bar_says(NOW, 0, "Updated just now"));
    CHECK(bar_says(NOW + 59, DAY, "Updated just now"));
    CHECK(bar_says(NOW + 60, DAY, "Updated 1 min ago"));
    CHECK(bar_says(NOW + HOUR - 1, DAY, "Updated 59 min ago"));
    CHECK(bar_says(NOW + HOUR, DAY, "No report for 1 h"));
    CHECK(bar_says(NOW + DAY - 1, DAY, "No report for 23 h"));
    CHECK(bar_says(NOW + DAY, DAY, "No report for 1 day"));
    CHECK(bar_says(NOW + 2 * DAY - 1, DAY, "No report for 1 day"));
    CHECK(bar_says(NOW + 2 * DAY, DAY, "No report for 2 days"));
    CHECK(bar_says(NOW - 3, DAY, "Updated just now")); // the clock was corrected

    // Without a network
    CHECK(bar_says(NOW + 20 * MINUTE, -59, "Updated 20 min ago"));
    CHECK(bar_says(NOW + 20 * MINUTE, -60, "Connecting to Wi-Fi"));
    CHECK(bar_says(NOW + 20 * MINUTE, -599, "Connecting to Wi-Fi"));
    CHECK(bar_says(NOW + 20 * MINUTE, -600, "No Wi-Fi for 10 min"));
    CHECK(bar_says(NOW + DAY, -HOUR + 1, "No Wi-Fi for 59 min"));
    CHECK(bar_says(NOW + DAY, -HOUR, "No Wi-Fi for 1 h"));
    CHECK(bar_says(NOW + DAY, -DAY + 1, "No Wi-Fi for 23 h"));
    CHECK(bar_says(NOW + DAY, -DAY, "No Wi-Fi for 1 day"));
    CHECK(bar_says(NOW + 9 * DAY, -9 * DAY, "No Wi-Fi for 9 days"));

    // In step with the clock: a report at 12:30:50 is a minute old at 12:31:00
    take(claude("a", 41, THU_22), NOW + 50);
    CHECK(bar_says(NOW + 59, DAY, "Updated just now"));
    CHECK(bar_says(NOW + 60, DAY, "Updated 1 min ago"));

    bar_t b = bar_of(&panel, NOW, 1, -1, 0, "No Wi-Fi chosen");
    CHECK(!strcmp(b.news, "No Wi-Fi chosen") && b.trouble && b.no_wifi);
    b = bar_of(&panel, NOW, 1, 1, 0, "No Wi-Fi chosen"); // it is just being saved
    CHECK(!b.trouble && !b.no_wifi);

    // A network that comes and goes: a minute after the start, the words are a trouble, whatever they say
    for (int online = -59; online < 60; ++online) CHECK(!bar_of(&panel, 0, 59, online, 0, NULL).trouble && bar_of(&panel, 0, 60, online, 0, NULL).trouble);

    // The panel was off for more than an hour, so in the first two minutes old numbers are no trouble yet
    static const struct { int64_t running, online, no_server, later; const char *news; } starts[] = {
        {1, -1, 1, HOUR + 50, "Connecting to Wi-Fi"}, {119, -119, 119, DAY, "Connecting to Wi-Fi"}, {120, -120, 120, DAY, "No report for 23 h"},
        {3, 0, 3, HOUR + 50, "Getting the numbers"}, {119, 100, 119, DAY, "Getting the numbers"}, {119, 100, 0, DAY, "Getting the numbers"},
        {120, 100, 0, HOUR + 50, "No report for 1 h"}, {120, 60, 60, DAY, "Server not reached for 1 min"}, {120, 59, 120, HOUR + 50, "No report for 1 h"},
        {120, 120, 59, HOUR + 50, "No report for 1 h"}, {1, -1, 1, HOUR - 1, "Updated 59 min ago"}, {119, 119, 119, HOUR + 49, "Updated 1 h ago"},
    };
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        b = bar_of(&panel, NOW + starts[i].later, starts[i].running, starts[i].online, starts[i].no_server, NULL);
        const bool soon = starts[i].running < 120, calm = soon || starts[i].later < HOUR + 50, server = !strncmp(b.news, "Server", 6);
        const bool begins = soon && starts[i].later >= HOUR + 50, cut_off = begins || starts[i].online < 0 || starts[i].no_server >= 60;
        if (strcmp(b.news, starts[i].news) || b.trouble == calm || b.no_server != server || b.no_wifi || b.begins != begins || b.cut_off != cut_off) ++failures, printf("start %d: %s\n", (int)i, b.news);
    }

    // The words turn white when the tanks turn gray, at the same second
    for (int second = -70; second < 70; ++second)
        CHECK(bar_of(&panel, NOW + 50 + HOUR + second, WEEK, DAY, 0, NULL).trouble == (second >= 0) && (tank_of(&panel.list[0], NOW + 50 + HOUR + second, false, 0).look == TANK_GRAY) == (second >= 0));
    for (int minute = -60; minute < 3 * 24 * 60; minute += 7) for (int offline = 0; offline < 15; ++offline) {
        const int64_t now = NOW + minute * MINUTE, online = offline ? -offline * MINUTE : DAY;
        const bool gray = tank_of(&panel.list[0], now, offline >= 10, 0).look == TANK_GRAY;
        CHECK(bar_of(&panel, now, WEEK, online, 0, NULL).trouble == gray);
    }

    take(openai(37, WED_08), NOW + 3 * MINUTE); // the newest one is not the first in the list
    CHECK(bar_says(NOW + 4 * MINUTE, DAY, "Updated 1 min ago"));

    // The owner's server: small words after ten minutes, and large ones after a minute if all numbers are old
    static const struct { int64_t later, online, no_server; const char *news; } far_away[] = {
        {4 * MINUTE, DAY, 599, "Updated 1 min ago"}, {4 * MINUTE, DAY, 600, "Server not reached for 10 min"}, {4 * MINUTE, 600, DAY, "Server not reached for 1 day"},
        {4 * MINUTE, 599, DAY, "Updated 1 min ago"}, // the panel is in a new network, and is just calling it
        {HOUR, DAY, 3 * HOUR, "Server not reached for 3 h"}, {3 * MINUTE + DAY, DAY, 3 * HOUR, "Server not reached for 3 h"}, {HOUR, -HOUR, HOUR, "No Wi-Fi for 1 h"},
        {3 * MINUTE + HOUR, DAY, 59, "No report for 1 h"}, {3 * MINUTE + HOUR, 59, DAY, "No report for 1 h"}, {3 * MINUTE + HOUR, 60, 60, "Server not reached for 1 min"},
        {3 * MINUTE + HOUR, DAY, 0, "No report for 1 h"}, {3 * MINUTE + HOUR, -60, HOUR, "No report for 1 h"},
        {99 * DAY, 99 * DAY, 20 * DAY - 1, "Server not reached for 19 days"}, {99 * DAY, 99 * DAY, 20 * DAY, "Server not reached, 20 days"}, {99 * DAY, 99 * DAY, 99 * DAY, "Server not reached, 99 days"},
        {4 * MINUTE, -1, 0, "Updated 1 min ago"}, {4 * MINUTE, DAY, 0, "Updated 1 min ago"}, {4 * MINUTE, DAY, 59, "Updated 1 min ago"}, {4 * MINUTE, DAY, 60, "Updated 1 min ago"},
    };
    for (size_t i = 0; i < sizeof(far_away) / sizeof(far_away[0]); ++i) {
        b = bar_of(&panel, NOW + far_away[i].later, WEEK, far_away[i].online, far_away[i].no_server, NULL);
        const bool old = far_away[i].later >= 3 * MINUTE + HOUR, server = !strncmp(b.news, "Server", 6), cut_off = far_away[i].online < 0 || far_away[i].no_server >= 60;
        if (strcmp(b.news, far_away[i].news) || b.trouble != (old || !strncmp(b.news, "No ", 3)) || b.no_server != (old && server) || b.begins || b.cut_off != cut_off)
            ++failures, printf("server %d: %s\n", (int)i, b.news);
    }
    CHECK(!strcmp(bar_of(&panel, 0, WEEK, DAY, DAY, NULL).news, "No time from the internet"));
}

// ---- What the owner changes (6.4) ----

static bool order(const char *codes) // from left to right, then the removed ones
{
    char now[2 * KNOWN] = "", *to = now;
    for (int i = 0; i < panel.known; ++i) {
        if (i == panel.count) *to++ = '|';
        *to++ = panel.list[i].last.code[0];
    }
    if (!strcmp(now, codes)) return true;
    printf("the order is %s\n", now);
    return false;
}

static account_t *of(const char *code) { return find_account(&panel, code[0] == 'o' ? OPENAI : CLAUDE, code); }
static bool put(const char *code, int place) { return place_account(&panel, of(code), place); }

static void test_order(void)
{
    begin();
    take(claude("a", 10, THU_22), NOW);
    take(claude("b", 20, MON_09), NOW);
    take(claude("c", 30, TUE_14), NOW);
    take(openai(40, WED_08), NOW);
    CHECK(order("abco") && panel.list[2].added_at == NOW);
    CHECK(put("c", 0) && order("cabo") && put("c", 2) && order("abco") && put("a", 3) && order("bcoa") && put("a", 1) && order("baco"));
    CHECK(put("a", 1) && order("baco") && put("o", 0) && order("obac") && left("a") == 90 && left("o") == 60 && left("c") == 70);

    // Off the panel (acceptance test 18): reports go on, but nobody sees them
    CHECK(put("a", PLACES) && order("obc|a") && !on_panel(&panel, of("a")) && on_panel(&panel, of("c")));
    CHECK(take(claude("a", 15, THU_22), NOW + HOUR) == TAKEN && order("obc|a") && of("a")->last.weekly.used == 1500);
    CHECK(bar_says(NOW + HOUR, DAY, "No report for 1 h")); // of an account on the panel
    CHECK(take(claude("d", 40, NOW + DAY), NOW) == TAKEN && order("obcd|a"));
    CHECK(!put("a", 0) && order("obcd|a") && take(claude("e", 40, NOW + 2 * DAY), NOW) == FULL && order("obcd|a"));
    CHECK(take(claude("a", 16, THU_22), NOW + HOUR) == TAKEN);
    CHECK(put("d", PLACES) && order("obc|da") && put("a", 1) && order("oabc|d") && tank("a", NOW + HOUR).level == 84);
    CHECK(put("b", PLACES) && put("b", PLACES) && order("oac|bd") && put("d", 3) && order("oacd|b"));

    // Its time of the week stays its own (D-8)
    CHECK(take(claude("a", 90, MON_09), NOW) == MISFIT && take(claude("b", 21, MON_09), NOW) == TAKEN && clear_week(&panel, "b") && !of("b")->last.weekly.resets_at);

    // A new Claude account comes before OpenAI's only if that is the last one
    begin();
    take(openai(40, WED_08), NOW);
    take(claude("a", 10, THU_22), NOW);
    CHECK(order("ao") && put("o", 0) && take(claude("b", 20, MON_09), NOW) == TAKEN && order("oab"));

    // The panel remembers eight. The next one takes the place of that which nobody has reported for the longest time
    begin();
    for (char c = 'a'; c <= 'h'; ++c) {
        CHECK(take(claude((char[]){c, 0}, 10, THU_22 + (c - 'a') * HOUR), c == 'c' ? NOW : NOW + c) == TAKEN);
        if (c > 'd') continue;
        CHECK(put((char[]){c, 0}, PLACES));
    }
    CHECK(order("efgh|dcba") && take(claude("i", 10, WED_08), NOW + HOUR) == FULL && panel.known == KNOWN && put("e", PLACES));
    CHECK(take(claude("i", 10, WED_08), NOW + HOUR) == TAKEN && order("fghi|edba") && !strcmp(tank("i", NOW).name, "Claude C")); // c's letter is free
}

static void test_names(void)
{
    static const struct { const char *name; bool good; const char *shown; } cases[] = {
        {"Work", true, "Work"}, {"  Work 2 ", true, "Work 2"}, {"123456789012", true, "123456789012"}, {"1234567890123", false, ""},
        {"", true, "work"}, {"   ", true, "work"}, {"             ", false, ""}, {"บัญชีที่ทำงาน", false, ""}, {"บัญชีหลัก", true, "บัญชีหลัก"},
        {"กขคฆงจฉชซฌญฎ", true, "กขคฆงจฉชซฌญฎ"}, {"Größe – 50 €", false, ""}, {"Größe – 50%", true, "Größe – 50%"}, {"Work \U0001F600", false, ""}, {"\u4E2D", false, ""},
        {"\xE0\xB8", false, ""}, {"\xE0", false, ""}, {"a\x80", false, ""}, {"a\tb", false, ""}, {"\xF0\x9F\x98", false, ""},
    };
    begin();
    report_t r = claude("a", 10, THU_22);
    strcpy(r.email, "work@example.com");
    take(r, NOW);
    CHECK(says(tank("a", NOW), "work", "90", "resets", "Thu 22:00") && !strcmp(tank("a", NOW).more, "@example.com"));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        CHECK(name_account(of("a"), "before"));
        const bool good = name_account(of("a"), cases[i].name);
        const tank_t t = tank("a", NOW);
        if (good != cases[i].good || strcmp(t.name, good ? cases[i].shown : "before")) ++failures, printf("\"%s\" gives \"%s\"\n", cases[i].name, t.name);
        CHECK(!strcmp(t.more, strcmp(t.name, "work") ? "work" : "@example.com"));
    }
    CHECK(name_account(of("a"), "Studio") && take(r, NOW + 60) == TAKEN && put("a", PLACES) && put("a", 0) && !strcmp(tank("a", NOW).name, "Studio"));
    CHECK(clear_week(&panel, "a") && !strcmp(tank("a", NOW).name, "Studio"));
    report_t o = openai(10, WED_08);
    strcpy(o.email, "home@example.com");
    CHECK(take(o, NOW) == TAKEN && name_account(of("o"), "Codex") && !strcmp(tank("o", NOW).name, "Codex") && !strcmp(tank("o", NOW).more, "home"));
}

// Thousands of random changes, compared with the same ones made to two lines of text
static void test_random_changes(void)
{
    char shown[PLACES + 2] = "", gone[KNOWN + 2] = "", names[128][8] = {0};
    begin();
    for (int i = 0; i < 200000 && !failures; ++i) {
        const char c = (char)('a' + next(6)), code[] = {c, 0};
        char *const here = strchr(shown, c), *const there = strchr(gone, c);
        const int place = next(PLACES + 1), what = next(3);
        if (!here && !there) { // a new account
            const result_t result = take(claude(code, 10, THU_22), NOW);
            CHECK(result == (strlen(shown) == PLACES ? FULL : TAKEN));
            if (result == TAKEN) strcat(shown, code);
        } else if (!what) {
            CHECK(take(claude(code, 10, THU_22), NOW) == TAKEN);
        } else if (what == 1) {
            snprintf(names[(int)c], sizeof(names[0]), "%d", next(1000));
            CHECK(name_account(of(code), names[(int)c]));
        } else if (there && place < PLACES && strlen(shown) == PLACES) {
            CHECK(!put(code, place));
        } else {
            CHECK(put(code, place));
            char *const from = here ? here : there;
            memmove(from, from + 1, strlen(from));
            char *const line = place < PLACES ? shown : gone;
            char *to = place == PLACES ? line : line + ((size_t)place < strlen(line) ? (size_t)place : strlen(line));
            memmove(to + 1, to, strlen(to) + 1);
            *to = c;
        }
        char both[2 * KNOWN];
        snprintf(both, sizeof(both), "%s%s%s", shown, gone[0] ? "|" : "", gone);
        CHECK(order(both) && panel.count <= PLACES && panel.known <= KNOWN);
        for (int k = 0; k < panel.known; ++k) CHECK(!strcmp(panel.list[k].name, names[(int)panel.list[k].last.code[0]]));
    }
}

static void test_computers(void)
{
    seen_t list[SEEN] = {0};
    see_computer(list, "laptop", 1);
    see_computer(list, "mini PC", 2);
    CHECK(!strcmp(list[0].name, "mini PC") && !strcmp(list[1].name, "laptop") && list[1].at == 1 && !list[2].name[0]);
    see_computer(list, "laptop", 3);
    CHECK(!strcmp(list[0].name, "laptop") && list[0].at == 3 && !strcmp(list[1].name, "mini PC") && !list[2].name[0]);
    for (int i = 0; i < 2 * SEEN; ++i) see_computer(list, (char[]){(char)('a' + i), 0}, 4 + i);
    CHECK(list[0].name[0] == 'a' + 2 * SEEN - 1 && list[SEEN - 1].name[0] == 'a' + SEEN);
    see_computer(list, list[SEEN - 1].name, 99);
    CHECK(list[0].at == 99 && list[1].name[0] == 'a' + 2 * SEEN - 1 && list[SEEN - 1].name[0] == 'a' + SEEN + 1);

    static accounts_t all = {.known = 4, .list = {
        {.last.computer = "laptop", .reported_at = 50}, {.last.computer = "mini PC", .reported_at = 40},
        {.last.computer = "laptop", .reported_at = 30}, {.reported_at = 0}}}; // the last one has never reported
    memset(list, 0, sizeof(list));
    recall_computers(list, &all);
    CHECK(!strcmp(list[0].name, "laptop") && list[0].at == 50 && !strcmp(list[1].name, "mini PC") && list[1].at == 40 && !list[2].name[0]);
}

static void test_light(void) // U-8
{
    const int64_t midnight = NOW - 12 * HOUR - 30 * MINUTE, late = midnight + 3 * HOUR;
    const night_t usual = {46, 14, 6}, within = {2, 10, 3}, one = {2, 3, 1}, never = {14, 14, 1};
    for (int half = 0; half < 2 * HALVES; ++half) for (int second = 0; second < 1800; second += 1799) { // nobody is there
        const int64_t now = midnight + half * 1800 + second;
        const int h = half % HALVES;
        CHECK(light_of(&usual, now, 9999, 0, false) == (h >= 46 || h < 14 ? 6 : 10)); // from 23:00 until 07:00
        CHECK(light_of(&within, now, 9999, 0, false) == (h >= 2 && h < 10 ? 3 : 10)); // from 01:00 until 05:00
        CHECK(light_of(&one, now, 9999, 0, false) == (h == 2 ? 1 : 10));
        CHECK(light_of(&never, now, 9999, 0, false) == 10);                           // from 07:00 until 07:00
    }
    CHECK(light_of(&usual, late, 5000, 4941, false) == 10 && light_of(&usual, late, 5000, 4940, false) == 6); // 59 and 60 s after a touch
    CHECK(light_of(&usual, late, 5000, 5001, false) == 10);  // two tasks look at the clock
    CHECK(light_of(&usual, late, 5000, 100, true) == 10);    // another screen is open
    CHECK(light_of(&usual, late, 2, 0, false) == 6);         // after a planned restart, which keeps the time
    CHECK(light_of(&usual, 0, 2, 0, false) == 10 && light_of(&usual, 0, 59, 0, false) == 10 && light_of(&usual, 0, 60, 0, false) == 6); // after a power cut
    CHECK(light_of(&usual, 0, 5000, 4990, false) == 10 && light_of(&usual, 0, 5000, 100, false) == 6 && light_of(&usual, 0, 5000, 0, true) == 10);
    CHECK(light_of(&never, 0, 5000, 0, false) == 10);
    CHECK(night_is_good(&usual) && night_is_good(&never) && night_is_good(&(night_t){0, 47, 10}));
    CHECK(!night_is_good(&(night_t){48, 14, 6}) && !night_is_good(&(night_t){46, 48, 6}) && !night_is_good(&(night_t){46, 14, 0}) && !night_is_good(&(night_t){46, 14, 11}));
}

static void test_fade(void)
{
    int up = 0, down = 0;
    for (int from = 1; from <= 1023; ++from) for (int to = 1; to <= 1023; ++to) {
        int looks = 0;
        for (int power = from, next; power != to && !failures; power = next, ++looks) {
            next = fade(power, to);
            CHECK(power < to ? next > power && next <= to : next < power && next >= to); // it always gets there, and never too far
        }
        if (from >= 22 && looks > (from < to ? up : down)) *(from < to ? &up : &down) = looks;
    }
    CHECK(up * 20 <= 700 && down * 20 <= 5500); // ms from step 1 to 10, and from there to a power of 1
    CHECK(fade(0, 1023) == 1023 && fade(1023, 0) == 0 && fade(0, 0) == 0 && fade(142, 142) == 142);
}

static void test_shift(void) // 12
{
    int places[5][11] = {0}, seen = 0;
    for (int64_t t = NOW; t < NOW + 200 * HOUR; t += HOUR) {
        const shift_t a = shift_of(t), b = shift_of(t + HOUR), again = shift_of(t + 40 * HOUR);
        CHECK(abs(a.x) <= 2 && abs(a.y) <= 5 && abs(a.x - b.x) == 1 && abs(a.y - b.y) == 1 && a.x == again.x && a.y == again.y);
        CHECK(shift_of(t + HOUR - NOW % HOUR - 1).x == a.x); // it moves at the full hour
        if (!failures && !places[a.x + 2][a.y + 5]++) ++seen;
    }
    CHECK(seen == 19 && places[0][0] + places[0][10] + places[4][0] + places[4][10]);
    CHECK(!shift_of(0).x && !shift_of(0).y);
}

int main(void)
{
    test_one_week();
    test_same_week();
    test_openai();
    test_labels();
    test_places();
    test_fit();
    test_looks();
    test_five_hours();
    test_trust();
    test_login();
    test_dates();
    test_bar();
    test_order();
    test_names();
    test_random_changes();
    test_computers();
    test_other_fields();
    test_many_lives();
    test_light();
    test_fade();
    test_shift();
    printf(failures ? "%d FAILED\n" : "rules: all right\n", failures);
    return failures != 0;
}
