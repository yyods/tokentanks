#include "page.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"

static void add_account(cJSON *to, const accounts_t *all, const account_t *a, int64_t now)
{
    static const char *const looks[] = {[TANK_OUTLINE] = "outline", [TANK_BLUE] = "blue", [TANK_AMBER] = "amber", [TANK_RED] = "red", [TANK_GRAY] = "gray"};
    const report_t *const r = &a->last;
    const tank_t t = tank_of(a, now, false, 0);
    char ago[24], note[80];
    if (!r->weekly.resets_at) strcpy(note, "Waiting for the next report");
    else {
        tell_ago(ago, sizeof(ago), a->reported_at, now);
        snprintf(note, sizeof(note), now ? "Last report from %s, %s" : "Last report from %s", r->computer, ago);
    }
    cJSON *const o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "provider", r->provider == CLAUDE ? "claude" : "openai");
    cJSON_AddStringToObject(o, "account", r->code);
    cJSON_AddBoolToObject(o, "on_panel", on_panel(all, a));
    cJSON_AddBoolToObject(o, "new", now && a->added_at && now - a->added_at < DAY && !a->name[0]);
    cJSON_AddStringToObject(o, "name", a->name);
    cJSON_AddStringToObject(o, "label", t.name);
    cJSON_AddStringToObject(o, "more", t.more);
    cJSON_AddStringToObject(o, "email", r->email);
    cJSON_AddStringToObject(o, "plan", r->plan);
    cJSON_AddStringToObject(o, "note", note);
    cJSON_AddStringToObject(o, "number", t.number);
    cJSON_AddStringToObject(o, "look", looks[t.look]);
    cJSON_AddNumberToObject(o, "level", t.level);
    cJSON_AddNumberToObject(o, "line", t.line < 0 ? -1 : t.line / 100);
    cJSON_AddItemToArray(to, o);
}

char *page_state(const page_state_t *s)
{
    char clock[40] = "", ago[24];
    const time_t now = s->now;
    struct tm t;
    if (now) strftime(clock, sizeof(clock), "%A, %H:%M", localtime_r(&now, &t));
    cJSON *const o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "address", s->address);
    cJSON_AddStringToObject(o, "software", s->software);
    cJSON_AddStringToObject(o, "clock", clock);
    cJSON_AddStringToObject(o, "zone", s->settings->zone);
    cJSON *const night = cJSON_AddObjectToObject(o, "night");
    cJSON_AddNumberToObject(night, "from", s->settings->night.from);
    cJSON_AddNumberToObject(night, "until", s->settings->night.until);
    cJSON_AddNumberToObject(night, "light", s->settings->night.light);
    cJSON_AddStringToObject(o, "key", s->settings->key);
    cJSON_AddNumberToObject(o, "places", PLACES);
    cJSON *const accounts = cJSON_AddArrayToObject(o, "accounts");
    for (int i = 0; i < s->accounts->known; ++i) add_account(accounts, s->accounts, &s->accounts->list[i], s->now);
    cJSON *const computers = cJSON_AddArrayToObject(o, "computers");
    for (int i = 0; i < SEEN && s->computers[i].name[0]; ++i) {
        cJSON *const c = cJSON_CreateObject();
        tell_ago(ago, sizeof(ago), s->computers[i].at, s->now);
        cJSON_AddStringToObject(c, "name", s->computers[i].name);
        cJSON_AddStringToObject(c, "ago", s->now ? ago : "");
        cJSON_AddItemToArray(computers, c);
    }
    if (s->settings->server.host[0]) {
        char name[sizeof(s->settings->server.user) + sizeof(s->settings->server.host)];
        snprintf(name, sizeof(name), "%s@%s", s->settings->server.user, s->settings->server.host);
        cJSON *const server = cJSON_AddObjectToObject(o, "server");
        cJSON_AddStringToObject(server, "name", name);
        cJSON_AddBoolToObject(server, "open", s->link == LINK_OPEN);
        cJSON_AddStringToObject(server, "text", s->link_text);
    } else cJSON_AddNullToObject(o, "server");
    cJSON *const update = cJSON_AddObjectToObject(o, "update");
    cJSON_AddStringToObject(update, "step", s->update->step);
    cJSON_AddNumberToObject(update, "percent", s->update->percent);
    cJSON_AddStringToObject(update, "version", s->update->version);
    cJSON_AddStringToObject(update, "problem", s->update->problem);
    if (s->programs) cJSON_AddRawToObject(o, "programs", s->programs);
    else cJSON_AddNullToObject(o, "programs");
    char *const text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return text;
}

bool may_try(const tries_t *t, int64_t milliseconds) { return t->wrong < 5 || milliseconds - t->at >= 60000; }

void count_try(tries_t *t, bool right, int64_t milliseconds)
{
    t->wrong = right ? 0 : t->wrong + 1;
    t->at = milliseconds;
}
