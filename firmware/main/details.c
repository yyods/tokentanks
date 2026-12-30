#include "details.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

enum { EARLY = 300 };           // so much lower means that the limit was reset early (D-2)
enum { HALF_DAY = 12 * HOUR };  // too soon for a forecast, and too long without a reading to know who used it

static struct tm here(int64_t at)
{
    const time_t t = at;
    struct tm out;
    localtime_r(&t, &out);
    return out;
}

static int64_t day_after(int64_t first, int days) { return midnight(first + days * DAY + DAY / 2); } // first: a midnight

static bool same_day(int64_t a, int64_t b) { return midnight(a) == midnight(b); }

// ---- What the readings say ----

// The readings are rounded to whole points, and the last one is the present number. After an early reset, only what follows
// counts for the split, the pace and the forecast.
typedef struct {
    int64_t start;              // of the week
    int64_t since;              // of the part that counts
    const reading_t *list;
    int count;                  // of the readings
    int first;                  // the reading with which the part that counts begins
    int used;                   // the present number, not rounded
} use_t;

static int whole(int used) { return (used + 50) / 100; } // as on the tank

// Much less than before: the limit was reset early. But if all that was higher is from the last 12 hours, it can also be the
// old number of a session that had been idle since before such a reset. That one comes at once, and not in several steps.
static bool was_reset(const reading_t *r, int first, int i) // first: of the part that counts so far
{
    if (i == first || r[i].used > r[i - 1].used - EARLY) return false;
    int k = i;
    while (k > first && r[k - 1].used > r[i].used) --k;
    return r[i].at - r[k].at >= HALF_DAY || (r[i].used < EARLY && (k == first || r[k].used < r[i - 1].used));
}

// With some points used already, it was at some time after the reading before
static int64_t reset_at(const reading_t *r, int i) { return r[i].used < EARLY ? r[i].at : r[i - 1].at; }

static use_t use_of(const account_t *a, week_t *w)
{
    const int64_t start = a->last.weekly.resets_at - WEEK;
    use_t u = {.start = start, .since = start, .list = w->list, .count = w->count, .used = a->last.weekly.used};
    for (int i = 0; i < w->count; ++i) {
        reading_t *const r = &w->list[i];
        r->used = (uint16_t)(whole(r->used) * 100);
        if (r->at < start) r->at = (uint32_t)start;
        if (was_reset(w->list, u.first, i)) u.first = i;
        // Otherwise, what was higher than now was old, or has been corrected. So the numbers fall only where a part begins
        for (int k = i; k > u.first && w->list[k - 1].used > r->used; --k) w->list[k - 1].used = r->used;
    }
    if (u.first) u.since = reset_at(w->list, u.first);
    return u;
}

// ---- The chart ----

static int16_t across(const use_t *u, int64_t at)
{
    const int64_t x = ((at - u->start) * CHART_W + WEEK / 2) / WEEK;
    return (int16_t)(x < 0 ? 0 : x > CHART_W ? CHART_W : x);
}

static int16_t down(int used) { return (int16_t)((used * CHART_H + 5000) / 10000); }

// Of the points in one column, or of those in a level stretch, only the first and the last one are needed
static void add_spot(details_t *d, int16_t x, int16_t y)
{
    const spot_t *const s = d->level + d->spots;
    if (d->spots && s[-1].x == x && s[-1].y == y) return;
    if (d->spots >= 2 && ((s[-1].x == x && s[-2].x == x) || (s[-1].y == y && s[-2].y == y))) --d->spots;
    if (d->spots < MOST_SPOTS) d->level[d->spots++] = (spot_t){x, y};
}

static void draw_level(details_t *d, const use_t *u, int64_t until)
{
    const reading_t *const r = u->list, now = r[u->count - 1];
    if (r[0].computer) add_spot(d, 0, 0); // the panel saw the week begin
    for (int i = 0; i < u->count; ++i) {
        if (i && r[i].used < r[i - 1].used) { // reset early: straight up to 100%
            const int16_t x = across(u, reset_at(r, i));
            add_spot(d, x, down(r[i - 1].used));
            add_spot(d, x, 0);
        }
        add_spot(d, across(u, r[i].at), down(r[i].used));
    }
    const int16_t x = across(u, until > now.at ? until : now.at), y = down(now.used);
    add_spot(d, x, y);
    d->dot = (spot_t){x < 8 ? 8 : x > CHART_W - 8 ? CHART_W - 8 : x, y}; // all of it is in the chart
}

static void name_days(details_t *d, int64_t start, int64_t now)
{
    const int64_t first = midnight(start), end = start + WEEK;
    for (int i = 0, n = 0; i < 8; ++i) {
        const int64_t from = i ? day_after(first, i) : start, next = day_after(first, i + 1), to = next < end ? next : end;
        if (to - from < DAY / 2) continue; // its name has no room
        const struct tm day = here(from);
        strftime(d->days[n].name, sizeof(d->days[n].name), "%a", &day);
        d->days[n].x = (int16_t)((from + (to - from) / 2 - start) * CHART_W / WEEK);
        d->days[n++].today = now >= from && now < to;
    }
}

// The part of the week before the first reading, or the one after the last report. It needs its words, so if they have no
// room, place_labels() leaves both out.
static void mark_blank(details_t *d, int from, int to, const char *what, int64_t at, int64_t now)
{
    char when[16];
    tell_past(when, sizeof(when), at, now);
    snprintf(d->blank.text, sizeof(d->blank.text), "%s %s", what, when);
    d->blank.from = (int16_t)from, d->blank.to = (int16_t)to;
}

// ---- Who used it, and when ----

// Each rise belongs to the computer that reported it. Share 0 is what nobody saw: before the panel's first reading, or
// while no computer reported anything for half a day.
static void share(int *shares, const use_t *u)
{
    int before = 0;
    int64_t last = u->since;
    for (int i = u->first; i < u->count; ++i) {
        const reading_t r = u->list[i];
        const int rise = r.used - before;
        shares[rise >= EARLY && r.at - last >= HALF_DAY ? 0 : r.computer] += rise / 100;
        before = r.used;
        last = r.at;
    }
}

static void list_computers(details_t *d, const use_t *u, const week_t *w)
{
    enum { ROWS = 5 };
    int shares[MOST_COMPUTERS] = {0}, order[MOST_COMPUTERS], known = 0, n = 0;
    share(shares, u);
    for (int i = 1; i < MOST_COMPUTERS; ++i) {
        if (!shares[i]) continue;
        int k = known++;
        for (; k && shares[order[k - 1]] < shares[i]; --k) order[k] = order[k - 1]; // the largest first
        order[k] = i;
    }
    const int room = shares[0] ? ROWS - 1 : ROWS, rows = known > room ? room - 1 : known;
    for (; n < rows; ++n) {
        strcpy(d->parts[n].name, w->computers[order[n]]);
        d->parts[n].percent = shares[order[n]];
    }
    if (known > rows) {
        snprintf(d->parts[n].name, sizeof(d->parts[n].name), "%d others", known - rows);
        for (int i = rows; i < known; ++i) d->parts[n].percent += shares[order[i]];
        ++n;
    }
    if (shares[0]) {
        strcpy(d->parts[n].name, "not recorded");
        d->parts[n].percent = shares[0];
        d->parts[n].unknown = true;
    }
}

// How much was used at this time, on the chart's line
static int used_at(const use_t *u, int64_t at)
{
    int before = 0;
    int64_t last = u->list[u->first].computer ? u->since : u->list[u->first].at;
    for (int i = u->first; i < u->count; ++i) {
        const reading_t r = u->list[i];
        if (at < r.at) return at <= last ? before : before + (int)((r.used - before) * (at - last) / (r.at - last));
        before = r.used;
        last = r.at;
    }
    return before;
}

// For each day, what the chart's line falls on it. So a rise that was reported after a night or a weekend is spread over it.
static void list_days(details_t *d, const use_t *u, int64_t now)
{
    const int64_t first = midnight(u->since), last = u->list[u->count - 1].at;
    const reading_t begin = u->list[u->first];
    // What was used before the panel's first reading belongs to all days up to that one together
    if (!begin.computer && begin.used)
        while (begin.at >= day_after(first, d->together ? d->together : 1)) d->together += d->together ? 1 : 2;
    d->parts[0].unknown = d->together;
    d->by_day = true;
    for (int i = 0, before = 0; i < MOST_PARTS && day_after(first, i) < u->start + WEEK; ++i) {
        const int64_t at = day_after(first, i);
        const struct tm day = here(at);
        strftime(d->parts[i].name, sizeof(d->parts[i].name), "%a", &day);
        d->parts[i].name[2] = '\0'; // all eight must fit
        d->parts[i].today = same_day(at, now);
        if (at > last) {
            d->parts[i].percent = -1; // nobody knows yet
            continue;
        }
        const int used = whole(used_at(u, day_after(first, i + 1)));
        d->parts[i < d->together ? 0 : i].percent += used - before;
        before = used;
    }
}

// ---- Words ----

// "today 18:30", "Monday 11:30", in seven days "next Sunday", or "12 Dec" if that is long gone
static void tell_day(char *out, size_t size, int64_t at, int64_t now)
{
    const struct tm t = here(at);
    if (now - at >= 6 * DAY) tell_time(out, size, at, now);
    else strftime(out, size, same_day(at, now) ? "today %H:%M" : at >= day_after(midnight(now), 7) ? "next %A" : "%A %H:%M", &t);
}

// "at 18:30" for today, "on Monday at 11:30", or in seven days "next Sunday at 11:30"
static void tell_when(char *out, size_t size, int64_t at, int64_t now)
{
    const struct tm t = here(at);
    strftime(out, size, same_day(at, now) ? "at %H:%M" : at >= day_after(midnight(now), 7) ? "next %A at %H:%M" : "on %A at %H:%M", &t);
}

// "5 days 9 h", "15 h 13 min" or "40 min"
static void tell_length(char *out, size_t size, int64_t minutes)
{
    const int days = (int)(minutes / (24 * 60)), hours = (int)(minutes / 60 % 24), rest = (int)(minutes % 60);
    if (days) snprintf(out, size, hours ? "%d day%s %d h" : "%d day%s", days, days > 1 ? "s" : "", hours);
    else if (hours) snprintf(out, size, rest ? "%d h %d min" : "%d h", hours, rest);
    else snprintf(out, size, "%d min", rest);
}

// "28% a day". As long as it was no whole day, "3% in 5 h" says more.
static void tell_pace(char *out, size_t size, int used, int64_t seconds)
{
    if (seconds < DAY) {
        const bool minutes = seconds < HOUR;
        const int length = (int)(seconds < MINUTE ? 1 : seconds / (minutes ? MINUTE : HOUR));
        snprintf(out, size, minutes ? "%d%% in %d min" : "%d%% in %d h", whole(used), length);
        return;
    }
    const int percent = (int)((used * (int64_t)DAY + seconds * 50) / (seconds * 100));
    snprintf(out, size, !percent && used ? "under 1%% a day" : "%d%% a day", percent);
}

// The forecast has no minutes, because they would only seem exact. But it is never in the past, nor after the reset.
static int64_t half_hour(int64_t at, int64_t now, int64_t resets_at)
{
    enum { HALF = HOUR / 2 };
    int64_t rounded = (at + HALF / 2) / HALF * HALF;
    if (rounded <= now) rounded += HALF;
    if (rounded >= resets_at) rounded = (resets_at - 1) / HALF * HALF;
    return rounded > now ? rounded : at;
}

static void add_fact(details_t *d, const char *name, const char *value)
{
    int i = 0;
    while (i < MOST_FACTS && d->facts[i].name[0]) ++i;
    if (i == MOST_FACTS) return;
    snprintf(d->facts[i].name, sizeof(d->facts[i].name), "%s", name);
    snprintf(d->facts[i].value, sizeof(d->facts[i].value), "%s", value);
}

static int left_of(int used) { return 100 - whole(used); }

static bool five_counts(const report_t *r, int64_t now) { return now < r->five_hour.resets_at && r->five_hour.used > r->weekly.used; } // as in tank_of()

// u: for the two paces, or NULL
static void list_facts(details_t *d, const account_t *a, const week_t *w, const use_t *u, int64_t now)
{
    const report_t *const r = &a->last;
    char text[28];
    if (d->spots) {
        const int64_t minutes = r->weekly.resets_at / MINUTE - now / MINUTE; // in step with the clock
        tell_length(text, sizeof(text), minutes > 0 ? minutes : 1);
        add_fact(d, "Resets in", text);
    }
    if (u) {
        tell_pace(text, sizeof(text), u->used, now - u->since);
        add_fact(d, "Your pace", text);
        tell_pace(text, sizeof(text), 10000 - u->used, r->weekly.resets_at - now);
        add_fact(d, "Safe pace", text);
    }
    tell_ago(text, sizeof(text), a->reported_at, now);
    add_fact(d, "Last report", text);
    // Only live reports have Fable's limit. Its number must not look as new as the others if it is much older
    if (d->spots && r->fable.resets_at > now && left_of(r->weekly.used) && a->reported_at - w->fable_at <= HOUR) {
        snprintf(text, sizeof(text), "%d%% left", left_of(r->fable.used));
        add_fact(d, "Fable limit", text);
        const int64_t apart = r->fable.resets_at - r->weekly.resets_at;
        if (apart > SLACK || apart < -SLACK) tell_time(text, sizeof(text), r->fable.resets_at, now), add_fact(d, "Fable resets", text);
    }
    if (d->tank.look == TANK_GRAY && five_counts(r, now)) { // otherwise the headline says it
        const struct tm t = here(r->five_hour.resets_at);
        snprintf(text, sizeof(text), "%d%% until %02d:%02d", left_of(r->five_hour.used), t.tm_hour, t.tm_min);
        add_fact(d, "5-hour limit", text);
    }
    if (r->banked_resets >= 0) snprintf(text, sizeof(text), "%d", r->banked_resets), add_fact(d, "Banked resets", text);
}

static void end_with(details_t *d, int16_t x, int16_t y, const char *text) // the forecast, if there is room for it
{
    const spot_t end = {x < CHART_W - 7 ? x : CHART_W - 7, y}; // half of a ring
    const int dx = end.x - d->dot.x, dy = end.y - d->dot.y;
    if (dx * dx + dy * dy < 24 * 24) return;
    d->end = end;
    snprintf(d->end_text, sizeof(d->end_text), "%s", text);
}

static void foresee(details_t *d, const account_t *a, const use_t *u, int64_t now)
{
    const int64_t resets_at = a->last.weekly.resets_at, elapsed = now - u->since;
    char when[24];
    if (elapsed < HALF_DAY) {
        strcpy(d->headline, u->since > u->start ? "Was reset early" : "New week");
        if (d->tank.look != TANK_BLUE) snprintf(d->explanation, sizeof(d->explanation), "%d%% is used already. ", whole(u->used));
        strcat(d->explanation, "Too soon for a forecast");
        if (d->tank.look != TANK_BLUE) strcat(d->explanation, ".");
        return;
    }
    const int64_t end = u->used ? u->since + elapsed * 10000 / u->used : resets_at;
    if (end < resets_at) {
        const int64_t shown = half_hour(end, now, resets_at);
        tell_day(when, sizeof(when), shown, now);
        snprintf(d->headline, sizeof(d->headline), d->tank.look == TANK_BLUE ? "May run out %s" : "Runs out %s", when); // blue: nearly on pace
        const int hours = (int)((resets_at - end + HOUR / 2) / HOUR), days = (hours + 12) / 24;
        if (hours >= 36) snprintf(when, sizeof(when), "%d days", days);
        else if (hours >= 24) strcpy(when, "1 day");
        else if (hours) snprintf(when, sizeof(when), hours > 1 ? "%d hours" : "1 hour", hours);
        else strcpy(when, "Just");
        snprintf(d->explanation, sizeof(d->explanation), "%s before it resets, if you keep this pace", when);
        tell_past(when, sizeof(when), shown, now); // "18:30" for today, which has its name in white below the chart
        end_with(d, across(u, end), CHART_H, when);
        return;
    }
    strcpy(d->headline, "Lasts until it resets");
    const int then = 10000 - (int)(u->used * (resets_at - u->since) / elapsed), percent = whole(then);
    if (left_of(u->used) == 100) strcpy(d->explanation, "Almost nothing is used so far");
    else if (percent) snprintf(d->explanation, sizeof(d->explanation), "About %d%% will be left then, if you keep this pace", percent);
    else strcpy(d->explanation, "Under 1% will be left then, if you keep this pace");
    snprintf(when, sizeof(when), percent ? "%d%% left" : "under 1%% left", percent);
    end_with(d, CHART_W, down(10000 - then), when);
}

// The first state that fits counts, in the same order as on the home screen
static void explain(details_t *d, const account_t *a, const use_t *u, int64_t now, const char *offline)
{
    const report_t *const r = &a->last;
    const int64_t resets_at = r->weekly.resets_at, age = now - a->reported_at;
    const int left = left_of(u->used);
    char *const headline = d->headline, *const below = d->explanation, when[32];
    enum { H = sizeof(d->headline), B = sizeof(d->explanation) };
    if (now >= resets_at && !a->not_started) {
        tell_day(when, sizeof(when), resets_at, now);
        snprintf(headline, H, "Was reset %s", when);
        snprintf(below, B, "Probably full again. %s.", offline ? offline : "No new report since then");
    } else if (offline) {
        tell_past(when, sizeof(when), a->reported_at, now);
        snprintf(headline, H, "%s", offline);
        snprintf(below, B, "The numbers are from %s", when);
    } else if (age >= TOO_OLD) {
        tell_age(when, sizeof(when), age / MINUTE);
        snprintf(headline, H, "No report for %s", when);
        tell_when(when, sizeof(when), resets_at, now);
        if (!left) snprintf(below, B, "Nothing was left. It resets %s.", when);
        else snprintf(below, B, "Is %s awake and signed in?", r->computer);
    } else if (a->not_started) {
        strcpy(headline, "Its week has not started");
        strcpy(below, "It starts on first use and lasts 7 days");
    } else if (!left) {
        strcpy(headline, "Nothing left");
        tell_when(when, sizeof(when), resets_at, now);
        snprintf(below, B, "It resets %s", when);
    } else if (five_counts(r, now)) {
        const struct tm t = here(r->five_hour.resets_at);
        if (d->tank.level) snprintf(headline, H, "%d%% left until %02d:%02d", d->tank.level, t.tm_hour, t.tm_min);
        else snprintf(headline, H, "Nothing left until %02d:%02d", t.tm_hour, t.tm_min);
        snprintf(below, B, "That is the 5-hour limit. The week has %d%% left.", left);
    } else foresee(d, a, u, now);
}

static void show_login(details_t *d, int64_t until, int64_t now, bool silent) // silent: no report has come for long, although it could
{
    char day[16];
    tell_date(day, sizeof(day), until);
    strcpy(d->used, "Login on your server");
    if (now < until) snprintf(d->login, sizeof(d->login), "can end on %s", day);
    else strcpy(d->login, silent ? "has probably ended" : "can end any time");
}

void details_of(details_t *d, const account_t *a, week_t *w, int64_t now, const bar_t *bar, bool no_network, int64_t until)
{
    const report_t *const r = &a->last;
    memset(d, 0, sizeof(*d)); // all of it, so that two of them can be compared
    d->tank = tank_of(a, now, no_network, until);
    if (login_ends(until, now)) show_login(d, until, now, now - a->reported_at >= TOO_OLD && !bar->cut_off);
    const bool address = r->provider == CLAUDE && r->email[0] && !a->name[0];
    strcpy(d->title, address ? r->email : d->tank.name);
    snprintf(d->plan, sizeof(d->plan), address || !r->email[0] ? "%s" : r->plan[0] ? "%s, %s" : "%s%s", r->plan, r->email);

    if (!r->weekly.resets_at) { // cleared (6.4)
        strcpy(d->headline, "Waiting for the next report");
        strcpy(d->explanation, no_network || !now ? bar->news : "Its numbers were cleared");
        if (now) list_facts(d, a, w, NULL, now);
        return;
    }
    if (!now) {
        const struct tm t = here(a->reported_at);
        char day[16];
        tell_date(day, sizeof(day), a->reported_at);
        strcpy(d->headline, bar->news);
        snprintf(d->explanation, sizeof(d->explanation), "The numbers are from %s, %02d:%02d", day, t.tm_hour, t.tm_min);
        return;
    }
    const use_t u = use_of(a, w);
    const bool week = !d->tank.reset && !a->not_started, fresh = week && d->tank.look != TANK_GRAY;
    d->chart = true;
    if (week) {
        draw_level(d, &u, fresh ? now : a->reported_at);
        name_days(d, u.start, now);
        if (!fresh) mark_blank(d, d->dot.x, CHART_W, "no report\nsince", a->reported_at, now);
        else if (d->level[0].x) mark_blank(d, 0, d->level[0].x, "not recorded\nbefore", u.list[0].at, now);
    } else { // the week that has come or will come
        if (a->not_started) d->dot.x = 8;
        else mark_blank(d, 0, CHART_W, "no report\nsince", a->reported_at, now);
        if (r->provider == CLAUDE) name_days(d, now - (now - r->weekly.resets_at) % WEEK, now);
        else {
            strcpy(d->days[0].name, "first use"), d->days[0].x = 42;
            strcpy(d->days[1].name, "7 days later"), d->days[1].x = CHART_W - 60;
        }
    }
    explain(d, a, &u, now, no_network || bar->no_server ? bar->news : bar->begins ? "Getting the numbers" : NULL);
    list_facts(d, a, w, fresh && left_of(u.used) ? &u : NULL, now); // days without a report would count as days without use
    if (!week || d->login[0]) return;

    const int percent = whole(u.used);
    if (!percent) strcpy(d->used, u.used ? "Under 1% used" : "Nothing used");
    else {
        snprintf(d->used, sizeof(d->used), "%d%% used, by %s", percent, r->provider == OPENAI ? "day" : "computer");
        if (r->provider == OPENAI) list_days(d, &u, now);
        else list_computers(d, &u, w);
    }
}

// ---- The labels in the chart ----

typedef struct { int x1, y1, x2, y2; } area_t;

// Does a line come this close to the area? It goes from left to right, or straight down.
static bool meets(area_t r, spot_t a, spot_t b, int near)
{
    r = (area_t){r.x1 - near, r.y1 - near, r.x2 + near, r.y2 + near};
    if (b.x < r.x1 || a.x > r.x2) return false;
    int from = a.y, to = b.y;
    if (b.x > a.x) { // only the part above or below the area counts
        if (a.x < r.x1) from = a.y + (r.x1 - a.x) * (b.y - a.y) / (b.x - a.x);
        if (b.x > r.x2) to = a.y + (r.x2 - a.x) * (b.y - a.y) / (b.x - a.x);
    }
    return (from > to ? from : to) >= r.y1 && (from < to ? from : to) <= r.y2;
}

static bool is_off(area_t r, spot_t p, int radius) { return r.x1 > p.x + radius || r.x2 < p.x - radius || r.y1 > p.y + radius || r.y2 < p.y - radius; }

// Free of everything but the time-left line. The edges of the tinted area count too: no word lies half on it.
static bool is_free(const details_t *d, area_t r, bool blank)
{
    if (r.x1 < 0 || r.x2 > CHART_W || r.y1 < -8 || r.y2 > CHART_H - 6) return false;
    for (int i = 1; i < d->spots; ++i) if (meets(r, d->level[i - 1], d->level[i], 5)) return false;
    if (d->spots && (meets(r, d->level[0], (spot_t){d->level[0].x, CHART_H}, 2) || meets(r, d->dot, (spot_t){d->dot.x, CHART_H}, 2))) return false;
    if (d->dot.x && !is_off(r, d->dot, 14)) return false;
    if (d->end.x && (meets(r, d->dot, d->end, 4) || !is_off(r, d->end, 12))) return false;
    return !blank || (!meets(r, (spot_t){d->blank.from, 0}, (spot_t){d->blank.from, CHART_H}, 4) && !meets(r, (spot_t){d->blank.to, 0}, (spot_t){d->blank.to, CHART_H}, 4));
}

static bool is_apart(area_t a, area_t b) { return a.x1 >= b.x2 + 12 || b.x1 >= a.x2 + 12 || a.y1 >= b.y2 + 8 || b.y1 >= a.y2 + 8; }

void place_labels(const details_t *d, const int *widths, spot_t *places)
{
    enum { LINE = 25, LOW = CHART_H - 8 }; // between the two lines about the blank part
    area_t taken[LABELS];
    int count = 0;
    for (int i = 0; i < LABELS; ++i) places[i] = (spot_t){0, NOWHERE};
    if (!d->chart) return;

    const bool blank = d->blank.to - d->blank.from >= widths[LABEL_BLANK] + 32;
    if (blank) { // at the bottom, or if the time-left line is there, at the top
        const int x = d->blank.from + 16, y = d->blank.from < 264 ? 128 : 28;
        places[LABEL_BLANK] = (spot_t){(int16_t)x, (int16_t)y};
        taken[count++] = (area_t){x, y - 15, x + widths[LABEL_BLANK], y + LINE + 4};
    }

    if (d->end.x) {
        const int width = widths[LABEL_END], y = d->end.y;
        const spot_t tries[2] = {{(int16_t)(CHART_W - width), (int16_t)(y - 35)}, {(int16_t)(CHART_W - width), (int16_t)(y + 35)}};
        const spot_t beside = {(int16_t)(d->end.x + 17), LOW}; // elsewhere, the time could seem to be that of the reset
        for (int i = 0; i < (y == CHART_H ? 1 : 2); ++i) {
            const spot_t p = y == CHART_H ? beside : tries[i];
            const area_t r = {p.x, p.y - 18, p.x + width, p.y};
            if (!is_free(d, r, blank) || meets(r, (spot_t){0, 0}, (spot_t){CHART_W, CHART_H}, 4) || (blank && !is_apart(r, taken[0]))) continue;
            places[LABEL_END] = p;
            taken[count++] = r;
            break;
        }
    }

    // 16 px above the time-left line or 38 px below it, with nothing between the two: first the design's place on the side
    // that the level leaves free, then the one on the other side, then all along the line from the right to the left
    const bool below = d->tank.line <= d->tank.level * 100;
    for (int i = -2; i < 24; ++i) {
        const bool above = i < 0 ? (i == -2) != below : i % 2;
        const int x = i < 0 ? (above ? 484 : 328) : 580 - i / 2 * 48, y = x / 4 + (above ? -16 : 55);
        const area_t r = {x, y - 17 - (above ? 0 : 12), x + widths[LABEL_TIME], y + (above ? 12 : 0)};
        bool good = is_free(d, r, blank);
        for (int k = 0; k < count; ++k) good = good && is_apart(r, taken[k]);
        if (!good) continue;
        places[LABEL_TIME] = (spot_t){(int16_t)x, (int16_t)y};
        break;
    }
}
