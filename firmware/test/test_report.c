// Runs on the computer, not on the board: tools\test_firmware.ps1
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#include "cJSON.c" // the one in ESP-IDF
#pragma GCC diagnostic pop
static struct tm *localtime_r(const time_t *t, struct tm *out) { return *out = *gmtime(t), out; }
#include "../main/rules.c"
#include "../main/report.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

static const int64_t NOW = 1798263000;
static report_t r;

// The example in the PRD (7.3), with one part replaced
static const char example[] =
    "{\"v\":1,\"provider\":\"claude\",\"account\":\"a3f91c\",\"email\":\"work@example.com\",\"plan\":\"Ultra\",\"computer\":\"macbook\","
    "\"weekly\":{\"used_percentage\":45.0,\"resets_at\":1798729200}}";

static bool with(const char *part, const char *instead)
{
    char text[1024];
    const char *const at = strstr(example, part);
    if (!at) return printf("not in the example: %s\n", part), false;
    snprintf(text, sizeof(text), "%.*s%s%s", (int)(at - example), example, instead, at + strlen(part));
    return read_report(text, NOW, &r);
}

// What a computer says once a minute (PRD 7.6)
static hello_t h;

// What the settings page wants (PRD 6.4)
static change_t c;

static bool change(const char *fields)
{
    char text[1024];
    snprintf(text, sizeof(text), "{\"v\":1,%s}", fields);
    return read_change(text, &c);
}

static bool used(const char *number) { return with("45.0", number); }
static bool resets(const char *number) { return with("1798729200", number); }
static bool also(const char *fields) { return with("\"v\":1,", fields); }

int main(void)
{
    CHECK(read_report(example, NOW, &r));
    CHECK(r.provider == CLAUDE && !strcmp(r.code, "a3f91c") && !strcmp(r.email, "work@example.com") && !strcmp(r.plan, "Ultra") && !strcmp(r.computer, "macbook"));
    CHECK(r.weekly.used == 4500 && r.weekly.resets_at == 1798729200 && !r.five_hour.resets_at && !r.fable.resets_at && r.banked_resets == -1 && !r.live && !r.test);

    CHECK(also("\"v\":1,\"five_hour\":{\"used_percentage\":28.99,\"resets_at\":1798270000},\"fable\":{\"used_percentage\":0,\"resets_at\":1798729200},"
               "\"live\":true,\"test\":true,\"banked_resets\":3,\"from_the_future\":[1,{\"a\":null}],"));
    CHECK(r.five_hour.used == 2899 && r.five_hour.resets_at == 1798270000 && r.fable.used == 0 && r.fable.resets_at == 1798729200 && r.live && r.test && r.banked_resets == 3);
    CHECK(also("\"v\":1,\"five_hour\":null,\"banked_resets\":null,\"live\":null,") && !r.five_hour.resets_at && r.banked_resets == -1 && !r.live);
    CHECK(with("claude", "openai") && r.provider == OPENAI && with("}}", "}}\r\n "));

    // Malformed, or a field that is needed is missing or has another type
    static const char *const bad[][2] = {
        {"\"v\":1", "\"v\":2"}, {"\"v\":1", "\"v\":\"1\""}, {"\"v\":1", "\"V\":1"}, {"claude", "Claude"}, {"claude", "gemini"}, {"\"claude\"", "1"},
        {"a3f91c", ""}, {"a3f91c", "12345678901234567"}, {"a3f91c", "a3 91c"}, {"a3f91c", "a3F91c"}, {"\"a3f91c\"", "7"}, {"macbook", ""}, {"macbook", "\\u0007"},
        {"\"macbook\"", "null"}, {"weekly", "daily"}, {"used_percentage", "used"}, {"resets_at", "resets"}, {"45.0", "null"}, {"45.0", "\"45\""}, {"45.0", "true"},
        {"{\"used_percentage\":45.0,\"resets_at\":1798729200}", "null"}, {"{\"used_percentage\":45.0,\"resets_at\":1798729200}", "[45,1798729200]"},
        {"}}", "}"}, {"}}", "}}x"}, {"}}", "}}}"}, {"{\"v\"", "[\"v\""}, {"\"v\":1,", "\"v\":1,\"five_hour\":{},"}, {"\"v\":1,", "\"v\":1,\"fable\":{\"used_percentage\":5},"},
        {"\"v\":1,", "\"v\":1,\"fable\":{\"used_percentage\":101,\"resets_at\":1798729200},"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        if (with(bad[i][0], bad[i][1])) ++failures, printf("accepted with %s\n", bad[i][1]);
    }
    CHECK(!read_report("", NOW, &r) && !read_report("null", NOW, &r) && !read_report("{}", NOW, &r) && !read_report("[]", NOW, &r) && !read_report("\"x\"", NOW, &r));

    // Out of range
    CHECK(used("0") && r.weekly.used == 0 && used("100") && r.weekly.used == 10000 && used("45.5") && r.weekly.used == 4550 && used("28.999999999999996") && r.weekly.used == 2900);
    CHECK(!used("-0.01") && !used("100.01") && !used("1e999") && !used("-1e999") && !used("NaN"));
    CHECK(resets("1798263000") && resets("1000000001") && r.weekly.resets_at == 1000000001); // over: take_report() ignores these
    CHECK(resets("1798954200") && !resets("1798954201") && !resets("1000000000") && !resets("0") && !resets("-5") && !resets("1798729200000") && !resets("1e300"));

    // Text of any length and with any bytes: only whole characters, and none that control something
    CHECK(with("macbook", "เครื่องคอมพิวเตอร์ที่บ้าน") && !strcmp(r.computer, "เครื่องคอม")); // 30 of 32 bytes
    CHECK(with("macbook", "12345678901234567890123456789012345") && strlen(r.computer) == 32);
    CHECK(with("macbook", "a\\u0001b\\u007f\\u009fc\\n") && !strcmp(r.computer, "abc"));
    CHECK(with("macbook", "\xF0\x9F\x92\xBB \xC3") && !strcmp(r.computer, "\xF0\x9F\x92\xBB "));      // cut off
    CHECK(with("macbook", "x\xC0\xAF\xE0\x80\xAF\xED\xA0\x80\xF8y\xFF\x80") && !strcmp(r.computer, "xy")); // no such characters
    CHECK(with("Ultra", "") && !r.plan[0] && with("\"plan\":\"Ultra\",", "") && !r.plan[0] && with("\"Ultra\"", "5") && !r.plan[0]);

    // More brackets than the small stack could take
    static char deep[4000];
    memset(deep, '[', sizeof(deep) - 1);
    CHECK(!read_report(deep, NOW, &r));

    // Any damage to a good report: nothing breaks, and what is accepted is in range and printable
    srand(1);
    int accepted = 0;
    for (int round = 0; round < 300000; ++round) {
        char text[sizeof(example)];
        memcpy(text, example, sizeof(text));
        for (int n = 1 + rand() % 3; n > 0; --n) text[rand() % (int)(sizeof(text) - 1)] = (char)(rand() % 4 ? 32 + rand() % 95 : rand() % 256);
        if (!read_report(text, NOW, &r)) continue;
        ++accepted;
        CHECK(r.weekly.used >= 0 && r.weekly.used <= 10000 && r.weekly.resets_at > 0 && r.weekly.resets_at <= NOW + WEEK + DAY);
        CHECK(strlen(r.code) < sizeof(r.code) && r.code[0] && r.computer[0] && strlen(r.computer) < sizeof(r.computer) && strlen(r.plan) < sizeof(r.plan));
        for (const char *c = r.computer; *c; ++c) CHECK((unsigned char)*c >= 32 && (unsigned char)*c != 127);
        if (failures) break;
    }
    CHECK(accepted > 1000);

    CHECK(read_hello("{\"v\":1,\"computer\":\"laptop\"}", &h) && !strcmp(h.computer, "laptop") && !h.logins[0].code[0] && !h.logins[0].until);
    // Until when the logins of the owner's server last (U-13). What cannot be read is left out
    CHECK(read_hello("{\"v\":1,\"computer\":\"s\",\"logins\":[{\"account\":\"a81f36\",\"until\":1800230400},{\"account\":\"b4\",\"until\":1800000001.5}]}", &h));
    CHECK(!strcmp(h.logins[0].code, "a81f36") && h.logins[0].until == 1800230400 && !strcmp(h.logins[1].code, "b4") && h.logins[1].until == 1800000001 && !h.logins[2].code[0]);
    static const char *const no_logins[] = {"null", "3", "{}", "[]", "[3,null,\"x\",[],{}]", "[{\"account\":\"a\"}]", "[{\"until\":1800230400}]", "[{\"account\":\"a\",\"until\":\"1800230400\"}]",
        "[{\"account\":\"a\",\"until\":0}]", "[{\"account\":\"a\",\"until\":-1800230400}]", "[{\"account\":\"a\",\"until\":1e11}]", "[{\"account\":\"A B\",\"until\":1800230400}]",
        "[{\"account\":\"\",\"until\":1800230400}]", "[{\"account\":\"12345678901234567\",\"until\":1800230400}]"};
    for (size_t i = 0; i < sizeof(no_logins) / sizeof(no_logins[0]); ++i) {
        char text[200];
        snprintf(text, sizeof(text), "{\"v\":1,\"computer\":\"s\",\"logins\":%s}", no_logins[i]);
        if (!read_hello(text, &h) || h.logins[0].code[0] || h.logins[0].until) ++failures, printf("logins: %s\n", no_logins[i]);
    }
    char many[600] = "{\"v\":1,\"computer\":\"s\",\"logins\":[{\"until\":3}";
    for (int i = 0; i < LOGINS + 3; ++i) snprintf(many + strlen(many), sizeof(many) - strlen(many), ",{\"account\":\"x%d\",\"until\":%d}", i, 1800000000 + i);
    strcat(many, "]}");
    CHECK(read_hello(many, &h) && !strcmp(h.logins[0].code, "x0") && !strcmp(h.logins[LOGINS - 1].code, "x7") && h.logins[LOGINS - 1].until == 1800000007);
    static const char *const no_hello[] = {"", "[\"v\"]", "{\"v\":1}", "{\"v\":2,\"computer\":\"laptop\"}", "{\"computer\":\"laptop\"}", "{\"v\":1,\"computer\":\"\"}", "{\"v\":1,\"computer\":3}",
        "{\"v\":1,\"computer\":\"\\n\"}", "{\"v\":1,\"computer\":\"laptop\"", deep};
    for (size_t i = 0; i < sizeof(no_hello) / sizeof(no_hello[0]); ++i) if (read_hello(no_hello[i], &h)) ++failures, printf("hello: %.60s\n", no_hello[i]);
    CHECK(read_hello("{\"v\":1,\"computer\":\"laptop\",\"news\":{\"a\":[1,2]}}", &h) && !strcmp(h.computer, "laptop")); // a newer reporter may say more

    // Where the owner's server is
#define SERVER_KEY "AAAAC3NzaC1lZDI1NTE5AAAAIAabcdefghijklmnopqrstuvwxyz+/0123456789ABCD"
#define AT(host, port, user, key) "{\"v\":1,\"host\":" host ",\"port\":" port ",\"user\":" user ",\"key\":" key
#define RIGHT AT("\"ws1.example.net\"", "2222", "\"me\"", "\"" SERVER_KEY "\"")
    whereabouts_t w;
    CHECK(read_whereabouts("{\"v\":1}", &w) && !w.host[0]); // only a question
    CHECK(read_whereabouts(RIGHT "}", &w) && !strcmp(w.host, "ws1.example.net") && !strcmp(w.user, "me") && w.port == 2222 && !strcmp(w.key, SERVER_KEY) && !w.local[0] && !w.local_port);
    CHECK(read_whereabouts(RIGHT ",\"local\":\"10.1.2.3\",\"local_port\":22}", &w) && !strcmp(w.local, "10.1.2.3") && w.local_port == 22);
    static const char *const nowhere[] = {
        "", "{}", "{\"host\":\"x\"}", RIGHT, RIGHT ",\"local\":\"10.1.2.3\"}", RIGHT ",\"local\":\"10.1.2.3\",\"local_port\":0}", RIGHT ",\"local\":\"\",\"local_port\":22}",
        RIGHT ",\"local\":\"fe80::1\",\"local_port\":22}", RIGHT ",\"local\":\"100.100.100.1000\",\"local_port\":22}",
        AT("\"\"", "2222", "\"me\"", "\"" SERVER_KEY "\"") "}", AT("3", "2222", "\"me\"", "\"" SERVER_KEY "\"") "}", AT("\"a b\"", "2222", "\"me\"", "\"" SERVER_KEY "\"") "}",
        AT("\"-oProxyCommand=x\"", "2222", "\"me\"", "\"" SERVER_KEY "\"") "}", AT("\"x\\\"y\"", "2222", "\"me\"", "\"" SERVER_KEY "\"") "}",
        AT("\"x\"", "0", "\"me\"", "\"" SERVER_KEY "\"") "}", AT("\"x\"", "65536", "\"me\"", "\"" SERVER_KEY "\"") "}", AT("\"x\"", "\"22\"", "\"me\"", "\"" SERVER_KEY "\"") "}",
        AT("\"x\"", "22", "\"\"", "\"" SERVER_KEY "\"") "}", AT("\"x\"", "22", "\"me you\"", "\"" SERVER_KEY "\"") "}", AT("\"x\"", "22", "\"a-name-of-33-letters-is-too-long-x\"", "\"" SERVER_KEY "\"") "}",
        AT("\"x\"", "22", "\"me\"", "\"" SERVER_KEY "x\"") "}", AT("\"x\"", "22", "\"me\"", "\"AAAAC3\"") "}", AT("\"x\"", "22", "\"me\"", "\"B" SERVER_KEY "\"") "}",
        AT("\"x\"", "22", "\"me\"", "\"BAAAC3NzaC1lZDI1NTE5AAAAIAabcdefghijklmnopqrstuvwxyz+/0123456789ABCD\"") "}", "{\"v\":2}",
    };
    CHECK(strlen(SERVER_KEY) == PUBLIC - 1);
    for (size_t i = 0; i < sizeof(nowhere) / sizeof(nowhere[0]); ++i) if (read_whereabouts(nowhere[i], &w)) ++failures, printf("whereabouts: %s\n", nowhere[i]);

    // Any damage to a good hello
    static const char hello[] = "{\"v\":1,\"computer\":\"laptop\",\"logins\":[{\"account\":\"a81f36\",\"until\":1800230400},{\"account\":\"b4\",\"until\":1800000001}]}";
    accepted = 0;
    for (int round = 0; round < 300000 && !failures; ++round) {
        char text[sizeof(hello)];
        memcpy(text, hello, sizeof(text));
        for (int n = 1 + rand() % 3; n > 0; --n) text[rand() % (int)(sizeof(text) - 1)] = (char)(rand() % 4 ? 32 + rand() % 95 : rand() % 256);
        if (!read_hello(text, &h)) continue;
        ++accepted;
        CHECK(h.computer[0] && strlen(h.computer) < sizeof(h.computer));
        for (int i = 0; i < LOGINS; ++i) CHECK(strlen(h.logins[i].code) < sizeof(h.logins[i].code) && !h.logins[i].code[0] == !h.logins[i].until);
    }
    CHECK(accepted > 1000);

#define ACCOUNT "\"provider\":\"claude\",\"account\":\"a81f36\""
    CHECK(change("\"do\":\"rename\"," ACCOUNT ",\"name\":\"งาน \\\"1\\\"\\n\"") && c.what == RENAME && c.provider == CLAUDE && !strcmp(c.code, "a81f36") && !strcmp(c.name, "งาน \"1\""));
    CHECK(change("\"do\":\"rename\",\"provider\":\"openai\",\"account\":\"a81f36\",\"name\":\"\"") && c.what == RENAME && c.provider == OPENAI && !c.name[0]);
    CHECK(change("\"do\":\"place\"," ACCOUNT ",\"place\":0") && c.what == PLACE && c.place == 0 && change("\"do\":\"place\"," ACCOUNT ",\"place\":3") && c.place == 3);
    CHECK(change("\"do\":\"place\"," ACCOUNT ",\"place\":null") && c.what == PLACE && c.place == PLACES);
    CHECK(change("\"do\":\"clear\"," ACCOUNT) && c.what == CLEAR && change("\"do\":\"new key\"") && c.what == NEW_KEY);
    CHECK(change("\"do\":\"zone\",\"zone\":\"Europe/Berlin\",\"rule\":\"CET-1CEST,M3.5.0,M10.5.0/3\"") && c.what == ZONE && !strcmp(c.name, "Europe/Berlin") && !strcmp(c.rule, "CET-1CEST,M3.5.0,M10.5.0/3"));
    CHECK(change("\"do\":\"night\",\"from\":46,\"until\":14,\"light\":6") && c.what == NIGHT && c.night.from == 46 && c.night.until == 14 && c.night.light == 6);
    CHECK(change("\"do\":\"night\",\"from\":0,\"until\":0,\"light\":10") && !c.night.from && !c.night.until && c.night.light == 10);
    // What is missing stays as it is on the panel
    CHECK(change("\"do\":\"night\",\"light\":3") && c.night.light == 3 && c.night.from == AS_BEFORE && c.night.until == AS_BEFORE);
    const night_t after = night_after((night_t){44, 12, 8}, c.night);
    CHECK(after.from == 44 && after.until == 12 && after.light == 3);
    CHECK(change("\"do\":\"night\",\"from\":46,\"until\":14") && c.night.from == 46 && c.night.until == 14 && c.night.light == AS_BEFORE);
    CHECK(change("\"do\":\"night\",\"until\":0") && c.night.from == AS_BEFORE && c.night.until == 0);
    CHECK(change("\"do\":\"no server\"") && c.what == NO_SERVER);
    // "code" would belong to a sign-in, which the panel must not have (PRD 4.6)
    static const char *const no_change[] = {
#define NIGHT_(from, until, light) "\"do\":\"night\",\"from\":" from ",\"until\":" until ",\"light\":" light
        NIGHT_("48", "14", "6"), NIGHT_("-1", "14", "6"), NIGHT_("302", "14", "6"), NIGHT_("46", "48", "6"), NIGHT_("46", "14", "0"), NIGHT_("46", "14", "11"),
        NIGHT_("\"46\"", "14", "6"), NIGHT_("null", "14", "6"), NIGHT_("46", "14", "1e999"), NIGHT_("46", "true", "6"), "\"do\":\"night\"",
        "\"do\":\"night\",\"light\":0", "\"do\":\"night\",\"light\":255", "\"do\":\"night\",\"from\":255,\"until\":14", "\"do\":\"night\",\"from\":null",
        "\"do\":\"dance\"", "\"do\":7", "\"do\":\"code\",\"id\":7,\"code\":\"abc#def\"", "\"DO\":\"new key\"", "\"do\":\"clear\"", "\"do\":\"clear\",\"provider\":\"claude\"", "\"do\":\"clear\",\"account\":\"a81f36\"",
        "\"do\":\"clear\",\"provider\":\"claude\",\"account\":\"a81 36\"", "\"do\":\"dance\"," ACCOUNT, "\"do\":\"dance\"," ACCOUNT ",\"place\":1", "\"do\":\"rename\"," ACCOUNT,
        "\"do\":\"rename\"," ACCOUNT ",\"name\":null", "\"do\":\"place\"," ACCOUNT, "\"do\":\"place\"," ACCOUNT ",\"place\":4", "\"do\":\"place\"," ACCOUNT ",\"place\":-1",
        "\"do\":\"place\"," ACCOUNT ",\"place\":\"1\"", "\"do\":\"place\"," ACCOUNT ",\"place\":1e999", "\"do\":\"zone\",\"zone\":\"Europe/Berlin\"", "\"do\":\"zone\",\"rule\":\"<+07>-7\"",
        "\"do\":\"zone\",\"zone\":\"x\",\"rule\":\"\"", "\"do\":\"zone\",\"zone\":\"x\",\"rule\":\"%n%n%n%n\"", "\"do\":\"zone\",\"zone\":\"x\",\"rule\":\"UTC 0\"",
        "\"do\":\"zone\",\"zone\":\"x\",\"rule\":\"<+07>-7<+07>-7<+07>-7<+07>-7<+07>-7<+07>-7<+07>-7<+07>-7<+07>-7<+07>-7\"",
    };
    for (size_t i = 0; i < sizeof(no_change) / sizeof(no_change[0]); ++i) if (change(no_change[i])) ++failures, printf("accepted: %s\n", no_change[i]);
    CHECK(!read_change("", &c) && !read_change("{\"do\":\"new key\"}", &c) && !read_change(deep, &c));

#define HEX32 "00112233445566778899aabbccddeeff"
    char riddle[65];
    CHECK(read_riddle("{\"v\":1,\"riddle\":\"" HEX32 "\"}", riddle) && !strcmp(riddle, HEX32) && read_riddle("{\"v\":1,\"riddle\":\"" HEX32 HEX32 "\"}", riddle) && strlen(riddle) == 64);
    static const char *const no_riddle[] = {
        "", "{}", "{\"v\":1}", "{\"riddle\":\"" HEX32 "\"}", "{\"v\":1,\"riddle\":\"\"}", "{\"v\":1,\"riddle\":7}", "{\"v\":1,\"riddle\":\"0" "0112233445566778899aabbccddeef\"}",
        "{\"v\":1,\"riddle\":\"" HEX32 HEX32 "0\"}", "{\"v\":1,\"riddle\":\"" HEX32 "X\"}", "{\"v\":1,\"riddle\":\"" HEX32 "\"}x", "[\"" HEX32 "\"]",
    };
    for (size_t i = 0; i < sizeof(no_riddle) / sizeof(no_riddle[0]); ++i) if (read_riddle(no_riddle[i], riddle)) ++failures, printf("accepted: %s\n", no_riddle[i]);
    printf(failures ? "%d FAILED\n" : "reports: all right\n", failures);
    return failures != 0;
}
