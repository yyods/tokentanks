// Runs on the computer, not on the board: tools\test_firmware.ps1
// When the panel calls its server, where, and what it says there. This is the real link.c with a made-up network and a clock that
// runs as fast as it can. Whether the library behind line.h talks to a real server is what tools\test_line.py tests.
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#undef min
#pragma GCC diagnostic ignored "-Wunused-parameter"

static void pass(int64_t ms);
static void wait_a_moment(int64_t ms);
#define vTaskDelay(ms) wait_a_moment(ms)
#include "stub/board.h"

typedef void *TaskHandle_t;
enum { pdPASS = 1, F_SETFL, O_NONBLOCK };
#define xTaskCreateWithCaps(task, name, size, arg, rank, handle, where) ((void)(handle), (task) == link_task ? pdPASS : 0)
#define uxTaskGetStackHighWaterMark(task) 1000
#define fcntl(s, what, how) ((void)(s))
#define getaddrinfo made_up_name
#define freeaddrinfo(found) ((void)(found))
#define socket(family, kind, how) ((kind) == SOCK_DGRAM ? 6 : 5)
#define connect(s, there, size) made_up_connect(s, (const void *)(there))
#define select(n, in, out, wrong, time) made_up_wait((n) - 1, (time)->tv_sec)
#define send(s, what, size, how) made_up_question(s, what, size)
#define recv(s, what, size, how) made_up_answer(s, what, size)
#define getsockopt(s, level, what, out, size) 0
#define setsockopt(s, level, what, in, size) ((void)(s))
#define htons(port) __builtin_bswap16(port)
#define ntohs(port) __builtin_bswap16(port)
#undef closesocket
#define closesocket(s) ((void)(s))
typedef struct { uint32_t addr; } ip_addr_t;
#define IP_IS_V4_VAL(a) true
#define ip_addr_isany_val(a) (!(a).addr)
#define ip_2_ip4(a) (a)
static const ip_addr_t *dns_getserver(uint8_t number);
static int made_up_name(const char *name, const char *unused, const struct addrinfo *how, struct addrinfo **out);
static int made_up_connect(int s, const struct sockaddr_in *there);
static int made_up_wait(int s, long seconds);
static size_t made_up_question(int s, const uint8_t *what, size_t size), made_up_answer(int s, uint8_t *what, size_t size);
#include "../main/link.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

// ---- The world ----

static struct {
    settings_t settings;
    char secret[SECRET];
    network_status_t net;
    bool reaches_local;                 // the panel is in a network with the same numbers as the server's
    opened_t local, wide;               // what happens at its address there, and at the one for everybody. LINE_LOST: nobody is there
    bool moved;                         // ws1 is gone, and ws2 is there
    enum { TELLS, IS_SILENT, SECOND_TELLS, KNOWS_NOTHING, NOBODY } names; // the name service, or the two of them
    const char *greets;                 // what the server says first
    int64_t says_every;                 // seconds between two messages
    int64_t breaks_after;               // seconds that a line lasts
} world;
static int64_t now_ms, ends_ms, opened_ms, said_ms;
static jmp_buf over;
static void (*happens)(int second);     // what changes meanwhile
static struct { int second; bool local; } calls[1000];
static int call_count, open_count, closed, logins_gone, answered, traffic[3];
static const char *incoming;
static char message[3000], written[100000];
static int64_t offered_time;
static bool dials_local;
static int secrets_made, starts;

int64_t esp_timer_get_time(void) { return now_ms * 1000; }
static void pass(int64_t ms)
{
    const int64_t before = now_ms / 1000;
    now_ms += ms;
    for (int64_t s = before + 1; happens && s <= now_ms / 1000; ++s) happens((int)s);
    if (now_ms >= ends_ms) longjmp(over, 1);
}
static void wait_a_moment(int64_t ms) // whatever it has just found out, the screen shows it meanwhile
{
    CHECK((status.state == LINK_NONE) == !world.settings.server.host[0]);
    pass(ms);
}

void settings_get(settings_t *out) { *out = world.settings; }
void settings_set_server(const whereabouts_t *there) { world.settings.server = *there; }
bool settings_secret(char out[SECRET]) { return strcpy(out, world.secret)[0]; }
void settings_set_secret(const char *secret) { strcpy(world.secret, secret); }
static bool strong;
void strong_random_begin(void) { strong = true; }
void strong_random_end(void) { strong = false; }
void network_get_status(network_status_t *out) { *out = world.net; }
void network_offer_time(int64_t now) { offered_time = now; }
void network_traffic(traffic_t seen) { ++traffic[seen]; }
bool network_reaches(const char *address) { return world.reaches_local && !strcmp(address, "10.1.2.3"); }
bool accounts_sandbox(void) { return false; }
void accounts_logins(const login_t list[LOGINS]) { CHECK(!list); ++logins_gone; }
int server_take(bool report, const char *text, bool from_server)
{
    CHECK(from_server && report == (strncmp(text, "{hello", 6) != 0));
    ++answered;
    return strlen(text) > 1500 ? 400 : strcmp(text, "{late}") ? 204 : 503;
}

static int asks;                        // which name service
static const ip_addr_t *dns_getserver(uint8_t number)
{
    static ip_addr_t services[2];
    services[0].addr = world.names == NOBODY ? 0 : 0x0101010a, services[1].addr = world.names == SECOND_TELLS ? 0x0201010a : 0;
    return &services[number];
}
static size_t made_up_question(int s, const uint8_t *what, size_t size)
{
    CHECK(s == 6 && size == 30 && !memcmp(what + 2, "\1\0\0\1\0\0\0\0\0\0\4pool\3ntp\3org\0\0\1\0\1", 28));
    return size;
}
static size_t made_up_answer(int s, uint8_t *what, size_t size)
{
    CHECK(s == 6 && size == 12);
    memcpy(what, world.names == KNOWS_NOTHING ? "TT\x81\x82\0\1\0\0\0\0\0\0" : "TT\x81\x80\0\1\0\4\0\0\0\0", 12);
    return size;
}
static int made_up_name(const char *name, const char *unused, const struct addrinfo *how, struct addrinfo **out)
{
    static struct addrinfo found;
    static struct sockaddr_in there;
    (void)unused, (void)how;
    CHECK(world.net.online);
    dials_local = !strcmp(name, "10.1.2.3");
    if (world.moved) world.wide = strcmp(name, "ws2.example.net") ? LINE_LOST : LINE_OPEN;
    CHECK(dials_local || !strcmp(name, "ws1.example.net") || !strcmp(name, "ws2.example.net"));
    calls[call_count].second = (int)(now_ms / 1000), calls[call_count++].local = dials_local;
    found.ai_addr = (struct sockaddr *)&there;
    *out = &found;
    return 0;
}
static int made_up_connect(int s, const struct sockaddr_in *there)
{
    if (s == 6) {
        CHECK(ntohs(there->sin_port) == 53);
        asks = (int)(there->sin_addr.s_addr >> 24);
        return 0;
    }
    CHECK(ntohs(there->sin_port) == (dials_local ? 22 : 2222));
    errno = EINPROGRESS;
    return -1;
}
static int made_up_wait(int s, long seconds)
{
    if (s == 6) {
        const bool silent = world.names == IS_SILENT || (world.names == SECOND_TELLS && asks == 1);
        CHECK(seconds == 2 && world.net.online);
        return pass(silent ? 2000 : 20), !silent;
    }
    if ((dials_local ? world.local : world.wide) != LINE_LOST) return pass(50), 1;
    CHECK(seconds == (dials_local ? 3 : 15));
    pass(seconds * 1000);
    return 0;
}

bool line_init(void) { ++starts; CHECK(strong); return true; }
bool line_new_secret(char out[SECRET]) { CHECK(strong); sprintf(out, "secret %d", ++secrets_made); return true; }
bool line_public(const char *secret, char out[PUBLIC]) { sprintf(out, "public of %s", secret); return true; }
opened_t line_open(int s, const char *user, const char *server, const char *secret)
{
    CHECK(s == 5 && !strcmp(user, "me") && !strncmp(server, "KEY", 3) && !strncmp(secret, "secret", 6) && !strong);
    pass(300);
    const opened_t result = dials_local ? world.local : world.wide;
    if (result == LINE_OPEN) incoming = world.greets, opened_ms = said_ms = now_ms, ++open_count;
    return result;
}
int line_read(char *to, size_t size, int milliseconds)
{
    if (world.breaks_after && now_ms - opened_ms >= world.breaks_after * 1000) return -1;
    if (!*incoming && world.says_every && now_ms - said_ms >= world.says_every * 1000) said_ms = now_ms, incoming = message;
    if (!*incoming) return pass(milliseconds), 0;
    size_t n = 1 + (size_t)rand() % 40; // in pieces of any size
    if (n > size) n = size;
    if (n > strlen(incoming)) n = strlen(incoming);
    memcpy(to, incoming, n);
    incoming += n;
    return (int)n;
}
bool line_write(const char *text, size_t size) { CHECK(strlen(written) + size < sizeof(written)); return strncat(written, text, size); }
void line_close(void) { ++closed; }
const char *line_problem(void) { return ""; }

static const whereabouts_t ws1 = {"ws1.example.net", "me", "10.1.2.3", "KEY1", 2222, 22}, ws2 = {"ws2.example.net", "me", "", "KEY2", 2222, 0};

// The panel has just been switched on and runs for so many seconds. Meanwhile, the world can change
static void days(int seconds, void (*changes)(int second))
{
    happens = changes;
    call_count = open_count = closed = logins_gone = answered = 0;
    memset(traffic, 0, sizeof(traffic));
    written[0] = '\0';
    now_ms = 0, ends_ms = seconds * 1000LL;
    memset(&status, 0, sizeof(status));
    offer.host[0] = '\0';
    link_start();
    if (!setjmp(over)) link_task(NULL);
}

static void at_home(void)
{
    memset(&world, 0, sizeof(world));
    world.settings.server = ws1;
    strcpy(world.secret, "secret");
    world.net.online = true;
    strcpy(world.net.address, "192.168.1.7");
    world.wide = LINE_OPEN;
    world.greets = "TokenTanks 1 1798263000\n";
    world.says_every = 60;
    strcpy(message, "computer {hello}\n");
}

static bool called_at(int n, ...) // so many calls in all, about at these seconds
{
    va_list list;
    va_start(list, n);
    bool good = call_count == n;
    for (int i = 0; i < n; ++i) {
        const int wanted = va_arg(list, int);
        good &= i < call_count && calls[i].second >= wanted && calls[i].second <= wanted + 1;
    }
    va_end(list);
    if (!good) for (int i = 0; i < call_count && i < 20; ++i) printf("%d%s", calls[i].second, i + 1 < call_count ? ", " : " seconds\n");
    return good;
}

// ---- What happens meanwhile ----

static void online_at_100(int s) { world.net.online = s >= 100; }
static void hotel_at_100(int s) { if (s == 100) strcpy(world.net.address, "10.0.0.8"); }
static void short_break(int s) { world.net.online = s < 100 || s >= 105; }
static void off_and_on(int s) { world.net.online = s < 1000 || s >= 1100; }
static void other_server_at_100(int s) { if (s == 100) strcpy(world.settings.server.host, "ws2.example.net"), strcpy(world.settings.server.key, "KEY2"); }
static void removed_at_100(int s) { if (s == 100) world.settings.server = (whereabouts_t){0}; }
static void back_at_1000(int s) { world.wide = s < 1000 ? LINE_LOST : LINE_OPEN; }
static void repaired_at_100(int s) { if (s == 100) world.wide = LINE_OPEN, link_offer(&ws1); }
static void told_all_the_time(int s) { if (s % 10 == 0) link_offer(&ws1); }
static void silent_at_300(int s) { if (s == 300) world.says_every = 0; }
static int yes_at;
static void yes_to_another(int s) // from then on, no complaint about the one before
{
    if (s == yes_at) link_decide(&ws2, true);
    if (s >= yes_at) CHECK((status.state == LINK_CALLING || status.state == LINK_OPEN) && status.since >= yes_at);
}
static void test_at_100(int s) // a test with made-up accounts begins, and ends at 200
{
    static char real[SECRET];
    if (s == 100) strcpy(real, world.secret), world.secret[0] = '\0', world.settings.server = (whereabouts_t){0};
    if (s == 150) CHECK(!strcmp(status.public_key, "public of secret 1") && status.state == LINK_NONE);
    if (s == 200) strcpy(world.secret, real), world.settings.server = ws1;
}

int main(void)
{
    // Without a server: no call, but the panel makes its key, once
    at_home(), memset(&world.settings.server, 0, sizeof(ws1)), world.secret[0] = '\0';
    days(1000, NULL);
    CHECK(!call_count && status.state == LINK_NONE && secrets_made == 1 && !strcmp(world.secret, "secret 1") && !strcmp(status.public_key, "public of secret 1"));

    // At home: one line that stays open. The time comes with the first word
    at_home();
    days(86400, NULL);
    CHECK(called_at(1, 0) && open_count == 1 && status.state == LINK_OPEN && status.since == 0 && offered_time == 1798263000 && !closed && logins_gone == 1);
    CHECK(traffic[TRAFFIC_GOOD] == 2 + answered && !traffic[TRAFFIC_LITTLE] && !traffic[TRAFFIC_NONE] && !status.inside); // the call, the greeting, each message
    CHECK(answered == 86400 / 60 - 1 || answered == 86400 / 60);
    CHECK(!strncmp(written, "204\n204\n", 8));

    // No network at first
    at_home(), world.net.online = false;
    days(200, online_at_100);
    CHECK(called_at(1, 100) && status.state == LINK_OPEN && status.since == 100);

    // Nobody answers: after 15 seconds of waiting each, longer and longer pauses, but never more than a minute
    at_home(), world.wide = LINE_LOST;
    days(400, NULL);
    CHECK(called_at(7, 0, 30, 75, 150, 225, 300, 375) && status.state == LINK_FAR && status.since == 0);
    CHECK(traffic[TRAFFIC_LITTLE] == 7 && !traffic[TRAFFIC_NONE] && !traffic[TRAFFIC_GOOD]);
    at_home(), world.wide = LINE_LOST, world.names = IS_SILENT; // the whole internet is away, or the Wi-Fi chip has its known fault
    days(395, NULL);
    CHECK(called_at(6, 0, 34, 83, 162, 241, 320) && status.state == LINK_CUT_OFF && status.since == 0);
    CHECK(traffic[TRAFFIC_NONE] == 6 && !traffic[TRAFFIC_LITTLE] && !traffic[TRAFFIC_GOOD]);
    at_home(), world.wide = LINE_LOST, world.names = SECOND_TELLS; // the first of two services is silent
    days(400, NULL);
    CHECK(called_at(7, 0, 32, 79, 156, 233, 310, 387) && status.state == LINK_FAR && traffic[TRAFFIC_LITTLE] == 6 && !traffic[TRAFFIC_NONE]);
    for (int names = KNOWS_NOTHING; names <= NOBODY; ++names) { // it answers that it cannot ask others, or this network has none
        at_home(), world.wide = LINE_LOST, world.names = names;
        days(400, NULL);
        CHECK(called_at(7, 0, 30, 75, 150, 225, 300, 375) && status.state == LINK_CUT_OFF && traffic[TRAFFIC_NONE] == 7 && !traffic[TRAFFIC_LITTLE]);
    }
    at_home(), world.wide = LINE_LOST;
    days(1100, back_at_1000);
    CHECK(status.state == LINK_OPEN && status.since == 1050); // the first attempt after that

    // The server turns the key down, or another one is there: it may count that
    at_home(), world.wide = LINE_DENIED;
    days(1900, NULL);
    CHECK(called_at(4, 0, 600, 1200, 1800) && status.state == LINK_DENIED && !answered && traffic[TRAFFIC_GOOD] == 4);
    at_home(), world.wide = LINE_OTHER;
    days(1900, NULL);
    CHECK(called_at(4, 0, 600, 1200, 1800) && status.state == LINK_OTHER);
    at_home(), world.wide = LINE_DENIED; // the owner repairs it, and gives the setup command once more, which waits for five minutes
    days(500, repaired_at_100);
    CHECK(called_at(2, 0, 180) && status.state == LINK_OPEN);
    at_home(), world.wide = LINE_DENIED; // however often: four calls in ten minutes
    days(1000, told_all_the_time);
    CHECK(called_at(6, 0, 180, 360, 540, 720, 900));
    at_home(), world.wide = LINE_OTHER; // but in the next network, all is new
    days(200, hotel_at_100);
    CHECK(called_at(2, 0, 100));

    // In the server's own network: its address there comes first. Another network can have the same numbers
    at_home(), world.reaches_local = true, world.local = LINE_OPEN, world.wide = LINE_LOST;
    days(1000, NULL);
    CHECK(called_at(1, 0) && calls[0].local && status.state == LINK_OPEN && status.inside);
    at_home(), world.reaches_local = true, world.local = LINE_LOST;
    days(1000, NULL);
    CHECK(called_at(2, 0, 3) && calls[0].local && !calls[1].local && status.state == LINK_OPEN && !status.inside);
    at_home(), world.reaches_local = true, world.local = LINE_OTHER;
    days(1000, NULL);
    CHECK(called_at(2, 0, 0) && calls[0].local && !calls[1].local && status.state == LINK_OPEN);
    at_home(), world.reaches_local = true, world.local = LINE_DENIED; // it is the right one, so the other way leads to the same answer
    days(500, NULL);
    CHECK(called_at(1, 0) && status.state == LINK_DENIED);
    at_home(), world.reaches_local = true, world.local = LINE_OTHER, world.wide = LINE_LOST;
    days(10, NULL);
    CHECK(status.state == LINK_CALLING);
    days(20, NULL);
    CHECK(status.state == LINK_FAR);

    // A line that breaks: at once, if it was a good one
    at_home(), world.breaks_after = 600;
    days(1500, NULL);
    CHECK(called_at(3, 0, 600, 1200) && closed == 2 && logins_gone == 1 && status.state == LINK_OPEN && status.since - calls[2].second <= 1);
    at_home(), world.breaks_after = 5; // and not without a pause, if it never lasts
    days(300, NULL);
    CHECK(called_at(6, 0, 20, 55, 120, 185, 250) && status.state != LINK_OPEN);
    at_home(), world.breaks_after = 0; // the server has fallen silent: it lost its power, or the panel its way there
    days(500, silent_at_300);
    CHECK(called_at(2, 0, 370) && closed == 1); // it was last heard at 240
    at_home(); // the Wi-Fi was away for five seconds, or for longer. The old line may have survived that
    days(200, short_break);
    CHECK(called_at(1, 0) && !closed);
    at_home(), world.breaks_after = 1050;
    days(1200, off_and_on);
    CHECK(called_at(2, 0, 1100));
    at_home();
    days(200, hotel_at_100);
    CHECK(called_at(2, 0, 100) && closed == 1);

    // The reporter does not run there, or something else does
    at_home(), world.greets = "Welcome to Ubuntu\nproblem The reporter does not run there\n";
    days(200, NULL);
    CHECK(called_at(5, 0, 15, 45, 105, 165) && status.state == LINK_SILENT && !answered);
    at_home(), world.greets = "Welcome to Ubuntu\nTokenTanks\nTokenTanks x\nusage {}\n", world.says_every = 2; // it talks, but never says who it is
    days(40, NULL);
    CHECK(status.state == LINK_SILENT && !answered && !written[0]);
    at_home(), world.greets = "Good morning, me!\r\n\nTokenTanks 1 1798263000\nusage {\"v\":1}\ncomputer {hello}\nusage {late}\nsomething new\n", world.says_every = 0;
    days(20, NULL);
    CHECK(status.state == LINK_OPEN && answered == 3 && !strcmp(written, "204\n204\n503\n404\n"));

    // A line that never ends is no danger, and the next one counts again
    at_home(), world.greets = "TokenTanks 1 1\n", world.says_every = 1;
    strcpy(message, "usage "), memset(message + 6, 'x', 2800), strcpy(message + 2806, "\nusage {}\n");
    days(3, NULL);
    CHECK(!strncmp(written, "400\n204\n400\n204\n", 16));

    // The owner takes the server away, or takes another one
    at_home();
    days(200, removed_at_100);
    CHECK(called_at(1, 0) && closed == 1 && logins_gone == 2 && status.state == LINK_NONE && status.since == 100 && traffic[TRAFFIC_GOOD] == 2 + answered + 1);
    at_home();
    days(200, other_server_at_100);
    CHECK(called_at(2, 0, 100) && logins_gone == 2 && status.state == LINK_OPEN && status.since >= 100 && status.since <= 102);
    for (yes_at = 1; yes_at < 300; ++yes_at) { // often because the one before is gone
        at_home(), world.moved = true;
        days(yes_at + 40, yes_to_another);
        CHECK(status.state == LINK_OPEN && status.since >= yes_at);
    }
    at_home(), secrets_made = 0; // a test never calls the real one, nor shows its key
    days(300, test_at_100);
    CHECK(called_at(2, 0, 200) && logins_gone == 3 && !strcmp(status.public_key, "public of secret") && status.state == LINK_OPEN);

    // Which server: the panel asks its owner, but not for the same one at another address
    whereabouts_t there = ws1, waits;
    at_home(), happens = NULL, ends_ms = INT64_MAX;
    strcpy(there.host, "ws2.example.net"), there.port = 22;
    CHECK(!link_offer(&there) && !strcmp(world.settings.server.host, "ws2.example.net") && !link_offered(&waits));
    strcpy(there.user, "root");
    CHECK(link_offer(&there) && link_offered(&waits) && !strcmp(waits.user, "root") && !strcmp(world.settings.server.user, "me"));
    link_decide(&waits, false);
    CHECK(!link_offered(&waits) && !strcmp(world.settings.server.user, "me"));
    strcpy(there.user, "me"), strcpy(there.key, "KEY2");
    CHECK(link_offer(&there) && link_offered(&waits) && (link_decide(&waits, true), !strcmp(world.settings.server.key, "KEY2")) && !link_offered(&waits));
    // Another one comes while the owner reads: "Yes" is about the one that they see, and then the panel asks about the other one
    strcpy(there.key, "KEY3");
    CHECK(link_offer(&there) && link_offered(&waits));
    whereabouts_t other = there;
    strcpy(other.key, "KEY4");
    CHECK(link_offer(&other) && (link_decide(&waits, true), !strcmp(world.settings.server.key, "KEY3")) && link_offered(&waits) && !strcmp(waits.key, "KEY4"));
    link_decide(&waits, false);
    CHECK(!link_offered(&waits) && !strcmp(world.settings.server.key, "KEY3") && link_offer(&other));
    pass(600000);
    CHECK(link_offered(&waits));
    pass(1000);
    CHECK(!link_offered(&waits));
    memset(&world.settings.server, 0, sizeof(ws1)); // the very first one
    CHECK(link_offer(&ws1) && !world.settings.server.host[0] && link_offered(&waits));

    if (failures) return printf("%d checks failed\n", failures), 1;
    puts("calling the server: all right");
    return 0;
}
