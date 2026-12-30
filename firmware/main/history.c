#include "history.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BETWEEN = 10 * MINUTE, KEPT = 30 * DAY };

static bool same_week(int64_t a, int64_t b) { return a - b <= SLACK && b - a <= SLACK; }
static bool same_number(int a, int b) { return (a + 50) / 100 == (b + 50) / 100; } // on the tank

static week_t *find_week(history_t *h, provider_t provider, const char *code)
{
    for (week_t *w = h->weeks; w < h->weeks + KNOWN; ++w) if (w->code[0] && w->provider == provider && !strcmp(w->code, code)) return w;
    return NULL;
}

// The place for an account's readings. A new one takes that of an account which the panel does not know any more.
static week_t *make_week(history_t *h, const accounts_t *all, provider_t provider, const char *code)
{
    week_t *w = find_week(h, provider, code);
    if (w) return w;
    for (w = h->weeks; w < h->weeks + KNOWN - 1; ++w) if (!w->code[0] || !find_account(all, w->provider, w->code)) break;
    memset(w, 0, sizeof(*w));
    w->provider = provider;
    snprintf(w->code, sizeof(w->code), "%s", code);
    return w;
}

static uint8_t line_of(week_t *w, const char *name) // of a computer
{
    int i = 1;
    while (i < MOST_COMPUTERS - 1 && w->computers[i][0] && strcmp(w->computers[i], name)) ++i;
    if (!w->computers[i][0]) snprintf(w->computers[i], sizeof(w->computers[i]), "%s", name);
    return (uint8_t)i; // after 14 others, all the rest are one
}

static void append(week_t *w, int64_t at, int used, int computer)
{
    if (w->count == MOST_READINGS) --w->count; // only if the number goes up and down all week. The last one must be right
    if (w->saved > w->count) w->saved = w->count;
    w->list[w->count++] = (reading_t){(uint32_t)at, (uint16_t)used, (uint8_t)computer};
}

void add_reading(history_t *h, const accounts_t *all, const report_t *r, int64_t known_at)
{
    const account_t *const a = find_account(all, r->provider, r->code);
    week_t *const w = make_week(h, all, r->provider, r->code);
    if (r->fable.resets_at) w->fable_at = a->reported_at;
    if (a->not_started) { // its time moves, so this is no week yet
        w->count = w->saved = 0;
        return;
    }
    const limit_t *const now = &a->last.weekly;
    int64_t at = a->reported_at;
    if (w->count && same_week(now->resets_at, w->resets_at)) {
        const reading_t *const last = &w->list[w->count - 1];
        if (at < last->at) at = last->at; // the clock was corrected
        // One every 10 minutes, and one for each point in between: two computers can report within that time, and each of
        // them has to get what it has used
        if (at / BETWEEN == last->at / BETWEEN && same_number(now->used, last->used)) return;
        append(w, at, now->used, line_of(w, a->last.computer));
        return;
    }
    // What was used before the panel knew the account can come from any computer. An account that was learned under a wrong
    // name (D-8) was not known either
    const bool other = r->provider == CLAUDE && w->count && !same_time_of_week(w->resets_at, now->resets_at);
    const bool seen = known_at && known_at <= now->resets_at - WEEK + SLACK && !other;
    w->resets_at = now->resets_at;
    w->count = w->saved = 0;
    memset(w->computers, 0, sizeof(w->computers));
    append(w, at, now->used, seen ? line_of(w, a->last.computer) : 0);
}

const week_t *week_of(const history_t *h, const account_t *a)
{
    const week_t *const w = find_week((history_t *)h, a->last.provider, a->last.code);
    return w && w->count && !a->not_started && same_week(w->resets_at, a->last.weekly.resets_at) ? w : NULL;
}

void copy_week(const history_t *h, const account_t *a, week_t *out)
{
    const week_t *const w = week_of(h, a);
    if (w) *out = *w;
    else memset(out, 0, sizeof(*out));
    const int64_t last = w ? w->list[w->count - 1].at : 0; // can be later: the clock was corrected, or the power was gone
    append(out, a->reported_at > last ? a->reported_at : last, a->last.weekly.used, w ? line_of(out, a->last.computer) : 0);
}

void clear_readings(history_t *h, const char *code)
{
    for (week_t *w = h->weeks; w < h->weeks + KNOWN; ++w)
        if (!strcmp(w->code, code) && w->count) w->cleared = w->resets_at, w->count = w->saved = 0;
}

// ---- Files: claude-a81f36-1798729200 has the week that ends then, with lines such as "1798380000 3500 laptop" ----

static const char *const providers[] = {[CLAUDE] = "claude", [OPENAI] = "openai"};

static bool read_name(const char *name, provider_t *provider, char code[17], int64_t *resets_at)
{
    char first[7], last[21], more;
    if (sscanf(name, "%6[a-z]-%16[0-9a-z]-%20[0-9]%c", first, code, last, &more) != 3) return false;
    *provider = strcmp(first, providers[CLAUDE]) ? OPENAI : CLAUDE;
    *resets_at = strtoll(last, NULL, 10);
    return !strcmp(first, providers[*provider]);
}

// A week that has a file already keeps it. Computers can differ by some seconds in when it ends, and after a power cut, or
// when the panel had forgotten the account, the first report counts again.
static bool find_file(char *out, size_t size, const char *folder, const page_t *page, int64_t resets_at)
{
    snprintf(out, size, "%s/%s-%s-%lld", folder, providers[page->provider], page->code, (long long)resets_at);
    DIR *const d = opendir(folder);
    if (!d) return false;
    for (const struct dirent *e; errno = 0, (e = readdir(d));) {
        provider_t provider;
        char code[17];
        int64_t theirs;
        if (read_name(e->d_name, &provider, code, &theirs) && provider == page->provider && !strcmp(code, page->code) && same_week(theirs, resets_at))
            snprintf(out, size, "%s/%s", folder, e->d_name);
    }
    const bool whole = !errno; // of readdir
    closedir(d);
    return whole;
}

bool take_page(const week_t *w, page_t *out)
{
    *out = (page_t){.provider = w->provider, .resets_at = w->resets_at, .cleared = w->cleared, .from = w->saved};
    strcpy(out->code, w->code);
    size_t length = 0;
    for (int i = w->saved; i < w->count && length + 64 < sizeof(out->text); ++i, ++out->count)
        length += (size_t)snprintf(out->text + length, sizeof(out->text) - length, "%lu %u %s\n", (unsigned long)w->list[i].at,
                                   w->list[i].used, w->computers[w->list[i].computer]);
    return out->count || out->cleared;
}

bool write_page(const char *folder, const page_t *page)
{
    char path[320];
    if (page->cleared) {
        if (!find_file(path, sizeof(path), folder, page, page->cleared)) return false;
        if (remove(path) && errno != ENOENT) return false; // it may never have been written
    }
    if (!page->count) return true;
    if (!find_file(path, sizeof(path), folder, page, page->resets_at)) return false;
    FILE *const f = fopen(path, "ab");
    if (!f) return false;
    const bool written = fputs(page->text, f) >= 0;
    return !fclose(f) && written; // it is safe from here on
}

void mark_page(history_t *h, const page_t *page)
{
    week_t *const w = find_week(h, page->provider, page->code);
    if (!w) return;
    const bool same = w->resets_at == page->resets_at && w->saved == page->from;
    if (same && w->count < page->from + page->count) return; // cleared in the meantime, so the file has to go again
    if (same) w->saved += page->count;
    if (w->cleared == page->cleared) w->cleared = 0;
}

static bool read_file(week_t *w, const char *path)
{
    FILE *const f = fopen(path, "rb");
    if (!f) return false;
    char line[80];
    while (fgets(line, sizeof(line), f)) {
        char *rest;
        const int64_t at = strtoll(line, &rest, 10);
        const long used = strtol(rest, &rest, 10);
        rest[strcspn(rest, "\r\n")] = '\0';
        if (*rest++ != ' ' || used < 0 || used > 10000 || at < w->resets_at - WEEK - SLACK || at > w->resets_at + SLACK) continue;
        if (w->count && at < w->list[w->count - 1].at) continue;
        append(w, at, (int)used, *rest ? line_of(w, rest) : 0);
    }
    const bool whole = !ferror(f);
    fclose(f);
    return whole;
}

bool load_history(history_t *h, const accounts_t *all, const char *folder)
{
    DIR *const d = opendir(folder);
    if (!d) return false;
    bool whole = true;
    for (const struct dirent *e; errno = 0, (e = readdir(d));) {
        provider_t provider;
        char code[17], path[320];
        int64_t resets_at;
        if (!read_name(e->d_name, &provider, code, &resets_at)) continue;
        const account_t *const a = find_account(all, provider, code);
        if (a && !a->last.weekly.resets_at && a->reported_at && resets_at > a->reported_at) { // cleared, and then the power went
            week_t *const w = make_week(h, all, provider, code);
            if (resets_at > w->cleared) w->cleared = resets_at;
        }
        if (!a || !same_week(resets_at, a->last.weekly.resets_at)) continue;
        week_t *const w = make_week(h, all, provider, code);
        if (w->count) continue;
        w->resets_at = resets_at;
        snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
        whole = read_file(w, path) && whole;
        w->saved = w->count;
    }
    whole = !errno && whole; // of readdir
    closedir(d);
    return whole;
}

int tidy_history(const char *folder, int64_t now)
{
    int removed = 0;
    for (char path[320] = "x"; path[0];) {
        path[0] = '\0';
        DIR *const d = opendir(folder);
        if (!d) return -1;
        for (const struct dirent *e; !path[0] && (errno = 0, (e = readdir(d)));) {
            provider_t provider;
            char code[17];
            int64_t resets_at;
            if (read_name(e->d_name, &provider, code, &resets_at) && resets_at < now - KEPT) snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
        }
        const bool failed = !path[0] && errno;
        closedir(d); // before the file goes
        if (failed || (path[0] && remove(path))) return -1;
        removed += path[0] != '\0';
    }
    return removed;
}
