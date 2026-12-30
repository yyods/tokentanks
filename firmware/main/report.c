#include "report.h"

#include <string.h>

#include "cJSON.h"

// Copies whole, valid UTF-8 characters without control characters, as many as fit.
static void copy_text(char *to, size_t size, const char *from)
{
    const unsigned char *s = (const unsigned char *)(from ? from : "");
    size_t used = 0;
    while (*s) {
        static const unsigned smallest[] = {0, 0, 0x80, 0x800, 0x10000};
        const int length = *s < 0x80 ? 1 : *s >> 5 == 6 ? 2 : *s >> 4 == 14 ? 3 : *s >> 3 == 30 ? 4 : 0;
        unsigned code = length == 1 ? *s : *s & (0x7Fu >> length);
        int seen = 1;
        while (seen < length && s[seen] >> 6 == 2) code = code << 6 | (s[seen++] & 0x3Fu);
        const bool valid = length && seen == length && code >= smallest[length] && code <= 0x10FFFF && (code < 0xD800 || code > 0xDFFF);
        if (valid && code >= 0x20 && !(code >= 0x7F && code < 0xA0)) {
            if (used + (size_t)length >= size) break;
            memcpy(to + used, s, (size_t)length);
            used += (size_t)length;
        }
        s += seen;
    }
    to[used] = '\0';
}

// A limit may be missing. If it is there, both numbers must make sense.
static bool read_limit(const cJSON *report, const char *name, int64_t now, limit_t *out)
{
    *out = (limit_t){0};
    const cJSON *const limit = cJSON_GetObjectItemCaseSensitive(report, name);
    if (!limit || cJSON_IsNull(limit)) return true;
    const cJSON *const used = cJSON_GetObjectItemCaseSensitive(limit, "used_percentage");
    const cJSON *const resets_at = cJSON_GetObjectItemCaseSensitive(limit, "resets_at");
    if (!cJSON_IsNumber(used) || !cJSON_IsNumber(resets_at)) return false;
    // The longest limit is a week. A time far ahead would keep out all later reports. Written this way round, both
    // comparisons also fail for something that is no number.
    if (!(used->valuedouble >= 0 && used->valuedouble <= 100)) return false;
    if (!(resets_at->valuedouble > 1e9 && resets_at->valuedouble <= (double)(now + WEEK + DAY))) return false;
    out->used = (int)(used->valuedouble * 100 + 0.5);
    out->resets_at = (int64_t)resets_at->valuedouble;
    return true;
}

static bool read_code(const cJSON *from, char out[17])
{
    const char *const code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(from, "account"));
    const size_t length = code ? strlen(code) : 0;
    if (!length || length >= 17 || strspn(code, "0123456789abcdefghijklmnopqrstuvwxyz") != length) return false;
    memcpy(out, code, length + 1);
    return true;
}

static bool read_provider(const cJSON *from, provider_t *out)
{
    const char *const provider = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(from, "provider"));
    if (!provider) return false;
    *out = strcmp(provider, "claude") ? OPENAI : CLAUDE;
    return *out == CLAUDE || !strcmp(provider, "openai");
}

static bool read_fields(const cJSON *root, int64_t now, report_t *out)
{
    const cJSON *const banked = cJSON_GetObjectItemCaseSensitive(root, "banked_resets");
    *out = (report_t){.banked_resets = -1};
    if (!read_provider(root, &out->provider) || !read_code(root, out->code)) return false;
    copy_text(out->plan, sizeof(out->plan), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "plan")));
    copy_text(out->email, sizeof(out->email), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "email")));
    copy_text(out->computer, sizeof(out->computer), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "computer")));
    if (cJSON_IsNumber(banked) && banked->valuedouble >= 0 && banked->valuedouble <= 1000) out->banked_resets = (int)banked->valuedouble;
    out->live = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "live"));
    out->test = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "test"));
    return out->computer[0] && read_limit(root, "weekly", now, &out->weekly) && out->weekly.resets_at
        && read_limit(root, "five_hour", now, &out->five_hour) && read_limit(root, "fable", now, &out->fable);
}

static cJSON *parse(const char *text)
{
    // The parser calls itself for each bracket inside another, and the stack is small. A report has four.
    int brackets = 0;
    for (const char *c = text; *c; ++c) brackets += *c == '{' || *c == '[';
    if (brackets > 20) return NULL;
    cJSON *const root = cJSON_ParseWithOpts(text, NULL, true); // true: nothing may follow it
    const cJSON *const v = cJSON_GetObjectItemCaseSensitive(root, "v");
    if (cJSON_IsObject(root) && cJSON_IsNumber(v) && v->valuedouble == 1) return root;
    cJSON_Delete(root);
    return NULL;
}

bool read_report(const char *text, int64_t now, report_t *out)
{
    cJSON *const root = parse(text);
    const bool good = root && read_fields(root, now, out);
    cJSON_Delete(root);
    return good;
}

// The rule goes to the C library, so it may have nothing but what such rules are made of
static bool read_zone(const cJSON *root, change_t *out)
{
    const char *const rule = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "rule"));
    copy_text(out->name, sizeof(out->name), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "zone")));
    if (!out->name[0] || !rule || strlen(rule) >= sizeof(out->rule)) return false;
    strcpy(out->rule, rule);
    return strlen(rule) >= 4 && rule[strspn(rule, "<>+-,./:0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")] == '\0';
}

// The page sends only what was moved there. The rest may have changed on the panel meanwhile
static bool read_night(const cJSON *root, night_t *out)
{
    static const char *const names[] = {"from", "until", "light"};
    uint8_t *const values[] = {&out->from, &out->until, &out->light};
    int found = 0;
    for (int i = 0; i < 3; ++i) {
        const cJSON *const n = cJSON_GetObjectItemCaseSensitive(root, names[i]);
        if (n && (!cJSON_IsNumber(n) || !(n->valuedouble >= 0 && n->valuedouble < HALVES))) return false;
        *values[i] = n ? (uint8_t)n->valuedouble : AS_BEFORE;
        if (n) ++found;
    }
    const night_t whole = night_after((night_t){0, 0, LIGHT_STEPS}, *out);
    return found && night_is_good(&whole);
}

static bool read_what(const cJSON *root, change_t *out)
{
    const char *const what = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "do"));
    if (!what) return false;
    if (!strcmp(what, "new key")) return out->what = NEW_KEY, true;
    if (!strcmp(what, "no server")) return out->what = NO_SERVER, true;
    if (!strcmp(what, "zone")) return out->what = ZONE, read_zone(root, out);
    if (!strcmp(what, "night")) return out->what = NIGHT, read_night(root, &out->night);
    if (!read_provider(root, &out->provider) || !read_code(root, out->code)) return false;
    if (!strcmp(what, "clear")) return out->what = CLEAR, true;
    if (!strcmp(what, "rename")) {
        const char *const name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "name"));
        copy_text(out->name, sizeof(out->name), name);
        return out->what = RENAME, name != NULL;
    }
    const cJSON *const place = cJSON_GetObjectItemCaseSensitive(root, "place"); // none: off the panel
    out->place = PLACES;
    if (!cJSON_IsNull(place)) {
        if (!cJSON_IsNumber(place) || !(place->valuedouble >= 0 && place->valuedouble < PLACES)) return false;
        out->place = (int)place->valuedouble;
    }
    return out->what = PLACE, !strcmp(what, "place");
}

bool read_change(const char *text, change_t *out)
{
    *out = (change_t){0};
    cJSON *const root = parse(text);
    const bool good = root && read_what(root, out);
    cJSON_Delete(root);
    return good;
}

// What cannot be read is left out. No tank depends on it
static void read_logins(const cJSON *from, login_t out[LOGINS])
{
    int count = 0;
    const cJSON *one;
    cJSON_ArrayForEach(one, from) {
        const cJSON *const until = cJSON_GetObjectItemCaseSensitive(one, "until");
        if (count == LOGINS || !cJSON_IsNumber(until) || !(until->valuedouble > 1e9 && until->valuedouble < 1e11)) continue;
        if (read_code(one, out[count].code)) out[count++].until = (int64_t)until->valuedouble;
    }
}

bool read_riddle(const char *text, char out[65])
{
    cJSON *const root = parse(text);
    const char *const riddle = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "riddle"));
    const size_t length = riddle ? strlen(riddle) : 0;
    const bool good = length >= 32 && length <= 64 && strspn(riddle, "0123456789abcdef") == length;
    if (good) memcpy(out, riddle, length + 1);
    cJSON_Delete(root);
    return good;
}

static const char LETTERS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

// A name of so many letters and digits at most, or one of these other characters
static bool read_name(const cJSON *from, const char *field, const char *others, char *out, size_t size)
{
    const char *const name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(from, field));
    if (!name || strlen(name) >= size || name[0] == '-') return false;
    for (const char *c = name; *c; ++c) if (!strchr(LETTERS, *c) && !strchr(others, *c)) return false;
    strcpy(out, name);
    return out[0];
}

static bool read_port(const cJSON *from, const char *field, uint16_t *out)
{
    const cJSON *const port = cJSON_GetObjectItemCaseSensitive(from, field);
    if (!cJSON_IsNumber(port) || !(port->valuedouble >= 1 && port->valuedouble <= UINT16_MAX)) return false;
    *out = (uint16_t)port->valuedouble;
    return true;
}

bool read_whereabouts(const char *text, whereabouts_t *out)
{
    static const char ed25519[] = "AAAAC3NzaC1lZDI1NTE5AAAAI"; // so begin all public keys of this kind
    *out = (whereabouts_t){0}; // all of it, because two of them are compared
    cJSON *const root = parse(text);
    const bool asks = root && !cJSON_GetObjectItemCaseSensitive(root, "host"), local = cJSON_GetObjectItemCaseSensitive(root, "local");
    const bool good = asks || (root && read_name(root, "host", ".-_:", out->host, sizeof(out->host)) && read_port(root, "port", &out->port)
        && read_name(root, "user", ".-_@+$", out->user, sizeof(out->user)) && read_name(root, "key", "+/", out->key, sizeof(out->key))
        && strlen(out->key) == sizeof(out->key) - 1 && !strncmp(out->key, ed25519, sizeof(ed25519) - 1)
        && (!local || (read_name(root, "local", ".", out->local, sizeof(out->local)) && read_port(root, "local_port", &out->local_port))));
    cJSON_Delete(root);
    return good;
}

bool read_hello(const char *text, hello_t *out)
{
    *out = (hello_t){0};
    cJSON *const root = parse(text);
    copy_text(out->computer, sizeof(out->computer), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "computer")));
    read_logins(cJSON_GetObjectItemCaseSensitive(root, "logins"), out->logins);
    cJSON_Delete(root);
    return out->computer[0];
}
