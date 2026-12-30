// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#include "cJSON.c" // the one in ESP-IDF
#pragma GCC diagnostic pop

static struct tm *localtime_r(const time_t *t, struct tm *out) // Bangkok
{
    const time_t there = *t + 7 * 3600;
    *out = *gmtime(&there);
    return out;
}
#include "../main/rules.c"
#include "../main/page.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

static const int64_t NOW = 1798263000, THU_22 = 1798729200; // Saturday 26 December 2026, 12:30 in Bangkok

static accounts_t all;
static seen_t computers[SEEN];
static settings_t settings = {.pin = "654321", .key = "0123456789abcdef", .zone = "Asia/Bangkok", .rule = "<+07>-7", .night = {46, 14, 6}};

static link_state_t link_now;

static cJSON *state(int64_t now, const char *programs)
{
    static const update_t update = {.step = "installing", .percent = 45, .version = "2026-12-29.0001-aaaaaaa", .problem = "it stopped (\"x\")"};
    const page_state_t s = {.accounts = &all, .computers = computers, .settings = &settings, .address = "192.168.1.20", .software = "0.5.0", .programs = programs,
                            .update = &update, .link = link_now, .link_text = "so \"far\"", .now = now};
    char *const text = page_state(&s);
    CHECK(text && !strstr(text, settings.pin)); // whoever sees the page knows it, but it never travels
    cJSON *const o = cJSON_Parse(text);
    CHECK(o);
    free(text);
    return o;
}

static cJSON *account(cJSON *o, int i) { return cJSON_GetArrayItem(cJSON_GetObjectItem(o, "accounts"), i); }

static bool is(cJSON *o, const char *name, const char *text)
{
    const char *const now = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, name));
    if (now && !strcmp(now, text)) return true;
    printf("%s is \"%s\"\n", name, now ? now : "missing");
    return false;
}

static double number(cJSON *o, const char *name) { return cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(o, name)); }
static bool on(cJSON *o, const char *name) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, name)); }

static void take(provider_t provider, const char *code, const char *email, double used, int64_t now)
{
    report_t r = {.provider = provider, .plan = "Ultra", .weekly = {(int)(used * 100), THU_22 + code[0] * HOUR}, .banked_resets = -1};
    strcpy(r.code, code);
    strcpy(r.email, email);
    strcpy(r.computer, "Anna's \"laptop\"");
    CHECK(take_report(&all, &r, now) == TAKEN);
}

static void test_tries(void)
{
    tries_t owner = {0}, stranger = {0};
    int64_t t = 1000;
    for (int i = 0; i < 5; ++i, t += 100) {
        CHECK(may_try(&stranger, t));
        count_try(&stranger, false, t);
    }
    CHECK(!may_try(&stranger, t) && !may_try(&stranger, t + 59000));
    CHECK(may_try(&owner, t)); // nobody can lock the owner out
    t += 60000;
    CHECK(may_try(&stranger, t));
    count_try(&stranger, false, t);
    CHECK(!may_try(&stranger, t + 59999) && may_try(&stranger, t + 60000));
    count_try(&stranger, true, t + 60000);
    CHECK(may_try(&stranger, t + 60001));
}

int main(void)
{
    test_tries();
    cJSON *o = state(0, NULL); // a new panel, which does not know the time yet
    CHECK(is(o, "address", "192.168.1.20") && is(o, "software", "0.5.0") && is(o, "clock", "") && is(o, "zone", "Asia/Bangkok") && is(o, "key", "0123456789abcdef"));
    cJSON *const night = cJSON_GetObjectItem(o, "night");
    CHECK(number(night, "from") == 46 && number(night, "until") == 14 && number(night, "light") == 6 && cJSON_GetArraySize(night) == 3);
    cJSON *const u = cJSON_GetObjectItem(o, "update");
    CHECK(is(u, "step", "installing") && number(u, "percent") == 45 && is(u, "version", "2026-12-29.0001-aaaaaaa") && is(u, "problem", "it stopped (\"x\")"));
    CHECK(number(o, "places") == 4 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "accounts")) == 0 && cJSON_GetArraySize(cJSON_GetObjectItem(o, "computers")) == 0);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(o, "programs")) && cJSON_IsNull(cJSON_GetObjectItem(o, "server")));
    cJSON_Delete(o);

    take(CLAUDE, "a", "work@example.com", 45, NOW);
    take(CLAUDE, "b", "home@example.org", 10, NOW);
    take(OPENAI, "c", "work@example.com", 30, NOW);
    CHECK(name_account(&all.list[1], "บ้าน <b>&\"") && place_account(&all, &all.list[0], PLACES));
    see_computer(computers, "Anna's \"laptop\"", NOW - 90);
    see_computer(computers, "<mini>", NOW);
    o = state(NOW + 60, "{\"version\":\"0.5.0\",\"systems\":[{\"system\":\"linux-amd64\",\"size\":5}]}");
    CHECK(is(o, "clock", "Saturday, 12:31") && cJSON_GetArraySize(cJSON_GetObjectItem(o, "accounts")) == 3);
    cJSON *a = account(o, 0);
    CHECK(is(a, "provider", "claude") && is(a, "account", "b") && on(a, "on_panel") && !on(a, "new") && is(a, "name", "บ้าน <b>&\"") && is(a, "label", "บ้าน <b>&\"") && is(a, "more", "home"));
    CHECK(is(a, "email", "home@example.org") && is(a, "plan", "Ultra") && is(a, "note", "Last report from Anna's \"laptop\", 1 min ago") && is(a, "number", "90"));
    CHECK(is(a, "look", "blue") && number(a, "level") == 90 && number(a, "line") == 100);
    a = account(o, 1);
    CHECK(is(a, "provider", "openai") && is(a, "label", "OpenAI") && is(a, "more", "work") && on(a, "new") && on(a, "on_panel"));
    a = account(o, 2);
    CHECK(is(a, "account", "a") && !on(a, "on_panel") && on(a, "new") && is(a, "label", "work") && is(a, "more", "@example.com") && is(a, "look", "amber"));
    CHECK(is(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "computers"), 0), "name", "<mini>") && is(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "computers"), 1), "ago", "3 min ago"));
    CHECK(is(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "programs"), "systems"), 0), "system", "linux-amd64"));
    cJSON_Delete(o);

    CHECK(clear_week(&all, "b"));
    o = state(NOW + DAY, NULL);
    a = account(o, 0);
    CHECK(is(a, "note", "Waiting for the next report") && is(a, "number", "–") && is(a, "look", "outline") && number(a, "line") == -1);
    CHECK(!on(account(o, 1), "new") && is(account(o, 1), "look", "gray") && is(account(o, 1), "note", "Last report from Anna's \"laptop\", 1 day ago"));
    cJSON_Delete(o);
    o = state(0, NULL); // after a power cut, until the time is known
    CHECK(is(account(o, 1), "note", "Last report from Anna's \"laptop\"") && !on(account(o, 2), "new"));
    CHECK(is(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "computers"), 0), "ago", ""));
    cJSON_Delete(o);

    // The owner's server
    settings.server = (whereabouts_t){.host = "ws1.example.net", .user = "me", .key = "KEY1", .port = 2222};
    for (link_now = LINK_CALLING; link_now <= LINK_SILENT; ++link_now) {
        o = state(NOW, NULL);
        cJSON *const server = cJSON_GetObjectItem(o, "server");
        CHECK(is(server, "name", "me@ws1.example.net") && on(server, "open") == (link_now == LINK_OPEN) && is(server, "text", "so \"far\""));
        cJSON_Delete(o);
    }
    printf(failures ? "%d FAILED\n" : "settings page: all right\n", failures);
    return failures != 0;
}
