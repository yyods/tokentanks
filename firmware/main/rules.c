#include "rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// ---- What a report changes ----

bool same_time_of_week(int64_t a, int64_t b)
{
    const int64_t apart = (a > b ? a - b : b - a) % WEEK;
    return apart <= SLACK || apart >= WEEK - SLACK;
}

// D-8. After some logins, Claude Code goes on naming the account from before. The numbers have no name, but each
// account resets at its own time of the week. The first time that the panel saw can also have come under a wrong name.
static bool fits(const accounts_t *all, const account_t *a, int64_t resets_at, int64_t now)
{
    const int64_t known = a->last.weekly.resets_at;
    if (!known || same_time_of_week(known, resets_at)) return true;
    bool doubtful = now >= known; // nobody has confirmed it since its week ended
    for (const account_t *other = all->list; other < all->list + all->known; ++other) { // a removed one keeps its time
        const int64_t theirs = other->last.weekly.resets_at;
        if (other == a || other->last.provider != CLAUDE || !theirs) continue;
        // A week after its last known week ended, this no longer counts. Otherwise two accounts that were learned the
        // wrong way round would keep each other's times for ever.
        if (same_time_of_week(theirs, resets_at) && now < theirs + WEEK) return false;
        if (same_time_of_week(theirs, known)) doubtful = true; // one of the two was learned under a wrong name
    }
    return doubtful;
}

// D-2. Within one week the highest number counts, because an idle session can bring an old one. Only a number that was
// read from the account at this moment, and is clearly lower, shows that the limit was reset early.
static limit_t merge(limit_t old, limit_t new, bool live, int64_t now)
{
    if (new.resets_at <= now) return old; // not reported, or over
    if (!old.resets_at || new.resets_at > old.resets_at + SLACK) return new;
    if (new.resets_at < old.resets_at - SLACK) return old;
    if (new.used > old.used || (live && new.used <= old.used - 300)) old.used = new.used;
    return old;
}

account_t *find_account(const accounts_t *all, provider_t provider, const char *code)
{
    for (const account_t *a = all->list; a < all->list + all->known; ++a)
        if (a->last.provider == provider && !strcmp(a->last.code, code)) return (account_t *)a;
    return NULL;
}

bool on_panel(const accounts_t *all, const account_t *a) { return a && a < all->list + all->count; }

static void move(accounts_t *all, int from, int to)
{
    const account_t a = all->list[from];
    for (; from < to; ++from) all->list[from] = all->list[from + 1];
    for (; from > to; --from) all->list[from] = all->list[from - 1];
    all->list[to] = a;
}

static account_t *add(accounts_t *all, provider_t provider)
{
    if (all->count == PLACES) return NULL;
    if (all->known == KNOWN) { // forget the removed one that nobody has reported for the longest time
        int oldest = all->count;
        for (int i = oldest + 1; i < KNOWN; ++i) if (all->list[i].reported_at < all->list[oldest].reported_at) oldest = i;
        move(all, oldest, --all->known);
    }
    char letter = 'A';
    for (int i = 0; i < all->known; ++i)
        if (all->list[i].last.provider == provider && all->list[i].letter == letter) ++letter, i = -1; // look again
    int at = all->count++;
    all->list[all->known] = (account_t){.letter = letter};
    while (at > 0 && all->list[at - 1].last.provider > provider) --at;
    move(all, all->known++, at);
    return &all->list[at];
}

static void forget(account_t *a) { a->last.weekly = a->last.five_hour = a->last.fable = (limit_t){0}; }

result_t take_report(accounts_t *all, const report_t *r, int64_t now)
{
    if (r->weekly.resets_at <= now) return OLD;
    account_t *a = find_account(all, r->provider, r->code);
    if (a && r->provider == CLAUDE) {
        if (!fits(all, a, r->weekly.resets_at, now)) return MISFIT;
        if (!same_time_of_week(a->last.weekly.resets_at, r->weekly.resets_at)) forget(a);
        if (r->weekly.resets_at < a->last.weekly.resets_at - SLACK) return OLD;
    }
    if (!a && (a = add(all, r->provider))) a->added_at = now;
    if (!a) return FULL;
    const report_t before = a->last;
    a->last = *r; // for OpenAI, the newest report counts (D-3)
    if (!r->email[0]) strcpy(a->last.email, before.email); // an older reporter must not take the label away
    if (r->provider == CLAUDE) {
        a->last.weekly = merge(before.weekly, r->weekly, r->live, now);
        a->last.five_hour = merge(before.five_hour, r->five_hour, r->live, now);
        if (!r->fable.resets_at) a->last.fable = before.fable; // only live reports have it
    }
    a->not_started = r->provider == OPENAI && !r->weekly.used && r->weekly.resets_at >= now + WEEK - SLACK;
    a->reported_at = now;
    return TAKEN;
}

bool clear_week(accounts_t *all, const char *code)
{
    bool found = false;
    for (account_t *a = all->list; a < all->list + all->known; ++a)
        if (!strcmp(a->last.code, code)) forget(a), found = true;
    return found;
}

// ---- What the owner changes (6.4) ----

// The letters that the fonts have (tools/make_fonts.py)
static bool has_letter(unsigned c)
{
    return (c >= 0x20 && c <= 0x7E) || (c >= 0xA0 && c <= 0xFF) || (c >= 0x0E01 && c <= 0x0E3A) || (c >= 0x0E3F && c <= 0x0E5B)
        || c == 0x2013 || c == 0x2014 || c == 0x2018 || c == 0x2019 || c == 0x201C || c == 0x201D || c == 0x2022 || c == 0x2026;
}

bool name_account(account_t *a, const char *name)
{
    int letters = 0;
    for (const unsigned char *s = (const unsigned char *)name; *s; ++letters) {
        const int length = *s < 0x80 ? 1 : *s >> 5 == 6 ? 2 : *s >> 4 == 14 ? 3 : 0;
        unsigned c = length == 1 ? *s : *s & (0x7Fu >> length);
        for (int i = 1; i < length; ++i) {
            if (s[i] >> 6 != 2) return false;
            c = c << 6 | (s[i] & 0x3Fu);
        }
        if (!length || letters == NAME_LETTERS || !has_letter(c)) return false;
        s += length;
    }
    strcpy(a->name, name + strspn(name, " ")); // nobody sees spaces around it
    for (size_t n = strlen(a->name); n && a->name[n - 1] == ' ';) a->name[--n] = '\0';
    return true;
}

bool place_account(accounts_t *all, const account_t *a, int place)
{
    const int from = (int)(a - all->list);
    const bool was = from < all->count, stays = place < PLACES;
    if (stays && !was && all->count == PLACES) return false;
    all->count += stays - was;
    move(all, from, !stays ? all->count : place < all->count ? place : all->count - 1);
    return true;
}

void see_computer(seen_t list[SEEN], const char *name, int64_t now)
{
    int i = 0;
    while (i < SEEN - 1 && list[i].name[0] && strcmp(list[i].name, name)) ++i;
    for (; i; --i) list[i] = list[i - 1];
    snprintf(list[0].name, sizeof(list[0].name), "%s", name);
    list[0].at = now;
}

void recall_computers(seen_t list[SEEN], const accounts_t *all)
{
    bool done[KNOWN] = {0};
    for (int n = 0; n < all->known; ++n) { // the oldest first
        int next = -1;
        for (int i = 0; i < all->known; ++i) if (!done[i] && (next < 0 || all->list[i].reported_at < all->list[next].reported_at)) next = i;
        done[next] = true;
        const account_t *const a = &all->list[next];
        if (a->reported_at && a->last.computer[0]) see_computer(list, a->last.computer, a->reported_at);
    }
}

// ---- What a tank shows ----

int64_t midnight(int64_t at)
{
    time_t then = at;
    struct tm t;
    localtime_r(&then, &t);
    then -= t.tm_hour * HOUR + t.tm_min * MINUTE + t.tm_sec;
    localtime_r(&then, &t);
    const int64_t off = t.tm_hour * HOUR + t.tm_min * MINUTE; // summer time has begun or ended that day
    then = off > DAY / 2 ? then + DAY - off : then - off;
    const time_t before = then - HOUR; // where the clock goes back from 01:00 to 00:00, a day has two of them. The first one counts
    struct tm b;
    localtime_r(&then, &t);
    localtime_r(&before, &b);
    return b.tm_mday == t.tm_mday ? before : then;
}

// The name of a past day is never that of today
void tell_time(char *out, size_t size, int64_t at, int64_t now)
{
    const time_t then = at, today = now;
    struct tm a, b;
    localtime_r(&then, &a);
    localtime_r(&today, &b);
    const bool same_day = a.tm_yday == b.tm_yday && a.tm_year == b.tm_year;
    strftime(out, size, same_day ? "today %H:%M" : now && now - at >= 6 * DAY ? "%d %b" : "%a %H:%M", &a);
    if (out[0] == '0') memmove(out, out + 1, strlen(out)); // 2 Jan, not 02 Jan
}

void tell_date(char *out, size_t size, int64_t at)
{
    const time_t then = at;
    struct tm t;
    localtime_r(&then, &t);
    strftime(out, size, "%a %d %b", &t);
    if (out[4] == '0') memmove(out + 4, out + 5, strlen(out + 4));
}

void tell_past(char *out, size_t size, int64_t at, int64_t now)
{
    char when[16];
    tell_time(when, sizeof(when), at, now);
    snprintf(out, size, "%s", when + (when[0] == 't' ? 6 : 0));
}

// The owner knows the accounts by their addresses. Two of them can differ only before the @, or only after it.
static void tell_whose(tank_t *t, const account_t *a)
{
    const report_t *const r = &a->last;
    const char *const at = strrchr(r->email, '@');
    const int name = at ? (int)(at - r->email) : 0;
    if (a->name[0] || r->provider == OPENAI) {
        if (a->name[0]) strcpy(t->name, a->name);
        else snprintf(t->name, sizeof(t->name), name || a->letter == 'A' ? "OpenAI" : "OpenAI %c", a->letter);
        snprintf(t->more, sizeof(t->more), "%.*s", name, r->email);
    } else if (name) {
        snprintf(t->name, sizeof(t->name), "%.*s", name, r->email);
        snprintf(t->more, sizeof(t->more), "%s", at);
    } else snprintf(t->name, sizeof(t->name), "Claude %c", a->letter);
}

int64_t safe_day(int64_t until) { return midnight(midnight(until) - 1); }

bool login_ends(int64_t until, int64_t now) { return until && now && now >= safe_day(until) - 2 * DAY; }

// Three days before it can end, by the calendar. Whoever signs in on the day that stands here is never too late
static void tell_login(char *out, size_t size, int64_t until, int64_t now)
{
    const time_t day = safe_day(until);
    struct tm t;
    localtime_r(&day, &t);
    strftime(out, size, now >= until ? "sign in again" : now >= day ? "sign in today" : "sign in by %a", &t);
}

tank_t tank_of(const account_t *a, int64_t now, bool no_network, int64_t until)
{
    if (!a) return (tank_t){.name = "Free", .look = TANK_OUTLINE, .line = -1, .free = true, .first = "tap to add"};
    tank_t t = {.number = "–", .look = TANK_OUTLINE, .line = -1};
    const report_t *r = &a->last;
    const bool ends = login_ends(until, now); // then that is the second text
    char when[16] = "on first use";
    tell_whose(&t, a);
    if (ends) tell_login(t.second, sizeof(t.second), until, now), t.small = true;
    if (!r->weekly.resets_at) { // cleared (6.4)
        strcpy(t.first, ends ? "no number yet" : "waiting for");
        if (!ends) strcpy(t.second, "the next report"), t.small = true;
        return t;
    }
    if (now && now >= r->weekly.resets_at && !a->not_started) { // probably full again, but nothing has confirmed it
        t.reset = true;
        tell_time(when, sizeof(when), r->weekly.resets_at, now);
        snprintf(t.first, sizeof(t.first), ends ? "reset %s" : "reset", when);
        if (!ends) strcpy(t.second, when);
        return t;
    }

    // An Ultra account that is not verified yet has a 5-hour limit too. The one with less left counts.
    const bool five = now && now < r->five_hour.resets_at && r->five_hour.used > r->weekly.used;
    const limit_t *limit = five ? &r->five_hour : &r->weekly;
    t.level = 100 - (limit->used + 50) / 100; // rounds the used part, as Claude Code's /usage does
    snprintf(t.number, sizeof(t.number), "%d", t.level);
    if (a->not_started) t.line = 10000;
    else if (now) {
        const int64_t line = (limit->resets_at - now) * 10000 / (five ? 5 * HOUR : WEEK);
        t.line = line > 10000 ? 10000 : (int)line;
    }
    const int64_t age = now - a->reported_at;
    t.look = !now || no_network || age >= TOO_OLD ? TANK_GRAY // it cannot be trusted (U-7)
        : t.level <= 10 ? TANK_RED : t.line - t.level * 100 > 1000 ? TANK_AMBER : TANK_BLUE;

    if (!a->not_started) tell_time(when, sizeof(when), limit->resets_at, now);
    const char *const verb = a->not_started ? "starts" : "resets", *const hour = strchr(when, ' ') + 1; // for five: it is near
    char line[sizeof(t.first)]; // both texts of a good tank in one, for when something else needs a place
    if (five) snprintf(line, sizeof(line), "5-hour limit, %s", hour);
    else snprintf(line, sizeof(line), "%s %s", verb, when);
    const bool late = now && age >= LATE; // U-6
    if (late) {
        char past[16];
        tell_past(past, sizeof(past), a->reported_at, now);
        snprintf(t.first, sizeof(t.first), "as of %s", past);
    } else strcpy(t.first, ends ? line : five ? "5-hour limit" : verb);
    if (ends) return t;
    if (late) strcpy(t.second, line), t.small = true;
    else if (five) snprintf(t.second, sizeof(t.second), "%s %s", verb, hour);
    else strcpy(t.second, when);
    return t;
}

// ---- The bar at the top ----

void tell_age(char *out, size_t size, int64_t minutes)
{
    const int hours = (int)(minutes / 60), days = hours / 24;
    if (days) snprintf(out, size, days == 1 ? "1 day" : "%d days", days);
    else if (hours) snprintf(out, size, "%d h", hours);
    else snprintf(out, size, "%d min", (int)minutes);
}

// In step with the clock: what happened at 12:30:50 is a minute old at 12:31:00
void tell_ago(char *out, size_t size, int64_t at, int64_t now)
{
    const int64_t minutes = now / MINUTE - at / MINUTE;
    char age[16];
    tell_age(age, sizeof(age), minutes);
    snprintf(out, size, minutes > 0 ? "%s ago" : "just now", age);
}

bar_t bar_of(const accounts_t *all, int64_t now, int64_t running, int64_t online, int64_t no_server, const char *fault)
{
    bar_t b = {.time = "--:--"};
    char age[16];
    if (now) {
        const time_t today = now;
        struct tm t;
        localtime_r(&today, &t);
        strftime(b.time, sizeof(b.time), "%H:%M", &t);
        tell_date(b.date, sizeof(b.date), now);
    }
    int64_t newest = 0;
    for (const account_t *a = all->list; a < all->list + all->count; ++a) if (a->reported_at > newest) newest = a->reported_at;
    const bool old = newest && now - newest >= TOO_OLD; // then all tanks are gray
    const int64_t patience = old ? MINUTE : LONG_OFFLINE;
    b.begins = old && running < 2 * MINUTE;
    b.cut_off = b.begins || online < 0 || no_server >= MINUTE;

    if (online < 0 && (fault || -online >= (now ? LONG_OFFLINE : MINUTE))) {
        b.trouble = b.no_wifi = true;
        tell_age(age, sizeof(age), -online / MINUTE);
        snprintf(b.news, sizeof(b.news), fault ? "%s" : "No Wi-Fi for %s", fault ? fault : age);
    } else if (online < 0 && (b.begins || (!old && (!now || -online >= MINUTE)))) { // the panel often finds its network again within seconds
        strcpy(b.news, "Connecting to Wi-Fi");
    } else if (!now) {
        strcpy(b.news, online >= MINUTE ? "No time from the internet" : "Getting the time");
    } else if (b.begins) {
        strcpy(b.news, "Getting the numbers");
    } else if (online >= patience && no_server >= patience) { // some networks do not let SSH through
        b.trouble = b.no_server = old;
        tell_age(age, sizeof(age), no_server / MINUTE);
        snprintf(b.news, sizeof(b.news), no_server >= 20 * DAY ? "Server not reached, %s" : "Server not reached for %s", age); // no room for more
    } else if (newest) {
        b.trouble = old;
        if (old) tell_age(age, sizeof(age), (now - newest) / MINUTE);
        else tell_ago(age, sizeof(age), newest, now);
        snprintf(b.news, sizeof(b.news), old ? "No report for %s" : "Updated %s", age);
    }
    if (!now && running >= MINUTE) b.trouble = true; // also when the network comes and goes
    return b;
}

// ---- The light and the place of the home screen ----

bool night_is_good(const night_t *n) { return n->from < HALVES && n->until < HALVES && n->light >= 1 && n->light <= LIGHT_STEPS; }

night_t night_after(night_t before, night_t change)
{
    if (change.from != AS_BEFORE) before.from = change.from;
    if (change.until != AS_BEFORE) before.until = change.until;
    if (change.light != AS_BEFORE) before.light = change.light;
    return before;
}

// It looks only at what is now, so the time may jump or come late. Without the time it can be night. Then the panel is bright for
// its first minute, to show that it lives, and after that only for a finger.
int light_of(const night_t *n, int64_t now, int64_t running, int64_t touched, bool reading)
{
    bool night = n->from != n->until; // the same time twice: it never gets dim
    if (night && now) {
        const time_t today = now;
        struct tm t;
        localtime_r(&today, &t);
        const int half = t.tm_hour * 2 + t.tm_min / 30;
        const bool begun = half >= n->from, goes_on = half < n->until;
        night = n->from < n->until ? begun && goes_on : begun || goes_on; // over midnight, one of the two is enough
    }
    const bool used = reading || ((touched || !now) && running - touched < MINUTE);
    return night && !used ? n->light : LIGHT_STEPS;
}

// Up in half a second, down in two to four. To dark and from there at once: there is no picture then
int fade(int power, int wanted)
{
    if (!power || !wanted) return wanted;
    const int up = power + power / 8 + 1, down = power - power / 64 - 1;
    return power < wanted ? (up < wanted ? up : wanted) : down > wanted ? down : wanted;
}

// To and fro by one pixel an hour. Its texts leave 3 px free at the sides, 8 at the top and 11 at the bottom. The way begins again
// after 40 hours, so it does not stand at the same place every evening.
shift_t shift_of(int64_t now)
{
    const int hour = (int)(now / HOUR % 40);
    return now ? (shift_t){abs(hour % 8 - 4) - 2, abs(hour % 20 - 10) - 5} : (shift_t){0};
}
