// Runs on the computer, not on the board: tools\test_firmware.ps1
// Does the panel notice that nothing gets through its Wi-Fi any more, and does it leave a healthy network alone? This is the
// real network.c with a made-up router, and a clock that runs as fast as it can.
#include <setjmp.h>
#include <stdarg.h>
#include <sys/time.h>
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"

#include "stub/board.h"

// ---- What network.c needs of ESP-IDF ----

static struct world world;
enum { ESP_ERR_INVALID_ARG = 0x102 };
static size_t strlcpy(char *to, const char *from, size_t size) { return (size_t)snprintf(to, size, "%s", from); }
static int64_t now_s, clock_is_ahead;   // seconds since the start, and what the panel's clock has beyond that
#define time(unused) (now_s + clock_is_ahead)
#define settimeofday(to, zone) (clock_is_ahead = (to)->tv_sec - now_s)

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(lock) ((void)(lock))
#define portEXIT_CRITICAL(lock) ((void)(lock))
#define xTaskCreate(task, name, size, arg, rank, handle) task(arg)
#define vTaskDelete(task) return

typedef const char *esp_event_base_t;
typedef void (*handler_t)(void *, esp_event_base_t, int32_t, void *);
#define ESP_EVENT_DEFINE_BASE(name) static const char name[] = #name
static const char WIFI_EVENT[] = "WIFI", IP_EVENT[] = "IP";
enum { ESP_EVENT_ANY_ID = -1, WIFI_EVENT_SCAN_DONE = 1, WIFI_EVENT_STA_CONNECTED = 4, WIFI_EVENT_STA_DISCONNECTED = 5, IP_EVENT_STA_GOT_IP = 0, IP_EVENT_STA_LOST_IP = 1 };
static esp_err_t esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size, int wait);
#define esp_event_handler_register(base, id, what, arg) ((void)(handler = (what)), ESP_OK)
#define esp_event_loop_create_default() ESP_OK
typedef void (*shutdown_handler_t)(void);
#define esp_unregister_shutdown_handler(handler) ((void)(handler))
#define gpio_set_level(pin, level) ((void)(level))
#define CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE 54
#define esp_timer_start_periodic(timer, every) ((void)(timer), ESP_OK)

typedef struct { uint32_t addr; } esp_ip4_addr_t, ip_addr_t;
#define ip_addr_set_ip4_u32(address, value) ((address)->addr = (value))
#define ESP_IP4TOADDR(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define IPSTR "%d.%d.%d.%d"
#define IP2STR(a) (int)((a)->addr & 255), (int)((a)->addr >> 8 & 255), (int)((a)->addr >> 16 & 255), (int)((a)->addr >> 24)
#define esp_ip4addr_ntoa(a, out, size) snprintf(out, size, IPSTR, IP2STR(a))
typedef struct { esp_ip4_addr_t ip, netmask, gw; } esp_netif_ip_info_t;
typedef struct { esp_netif_ip_info_t ip_info; } ip_event_got_ip_t;
static uint32_t esp_ip4addr_aton(const char *text)
{
    unsigned a, b, c, d;
    return sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 ? ESP_IP4TOADDR(a, b, c, d) : 0;
}
static esp_err_t esp_netif_get_ip_info(const char *unused, esp_netif_ip_info_t *out);
#define esp_netif_get_handle_from_ifkey(key) key
#define esp_netif_init() ESP_OK
#define esp_netif_create_default_wifi_sta() 0
#define esp_netif_set_hostname(netif, name) ((void)(netif))
typedef struct { void (*sync_cb)(struct timeval *); } esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(count, ...) {0}
#define esp_netif_sntp_init(how) ((void)(how), ESP_OK)
#define mdns_init() ESP_OK
#define mdns_register_hostname_changed_callback(what, arg) ((void)(what), ESP_OK)
#define mdns_hostname_set(name) ESP_OK
#define mdns_service_add(...) ESP_OK

typedef void *esp_ping_handle_t;
typedef struct { ip_addr_t target_addr; unsigned count, interval_ms, timeout_ms; } esp_ping_config_t;
typedef struct { void (*on_ping_success)(esp_ping_handle_t, void *), (*on_ping_timeout)(esp_ping_handle_t, void *); } esp_ping_callbacks_t;
#define ESP_PING_DEFAULT_CONFIG() {0}
enum { ESP_PING_COUNT_INFINITE = 0 };
static int64_t pinged_at;               // when the pings to the router began, or 0
#define esp_ping_new_session(how, callbacks, out) ((void)(callbacks), *(out) = &world, ESP_OK)
#define esp_ping_start(ping) (pinged_at = now_s)
#define esp_ping_stop(ping) (pinged_at = 0)
#define esp_ping_delete_session(ping) ((void)(ping))

typedef enum {
    WIFI_AUTH_OPEN, WIFI_AUTH_WPA2_PSK, WIFI_AUTH_WPA_WPA2_PSK, WIFI_AUTH_WPA3_PSK, WIFI_AUTH_WPA2_WPA3_PSK, WIFI_AUTH_WPA3_EXT_PSK,
    WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE, WIFI_AUTH_WPA2_ENTERPRISE, WIFI_AUTH_WPA3_ENTERPRISE, WIFI_AUTH_WPA2_WPA3_ENTERPRISE, WIFI_AUTH_WPA_ENTERPRISE,
} wifi_auth_mode_t;
typedef struct { uint8_t ssid[33]; int8_t rssi; wifi_auth_mode_t authmode; } wifi_ap_record_t;
typedef struct { struct { uint8_t ssid[32], password[64]; int scan_method, sort_method, sae_pwe_h2e; struct { wifi_auth_mode_t authmode; } threshold; } sta; } wifi_config_t;
typedef struct { int unused; } wifi_init_config_t;
typedef struct { uint32_t status; } wifi_event_sta_scan_done_t;
typedef struct { uint8_t ssid[32], ssid_len, channel; wifi_auth_mode_t authmode; } wifi_event_sta_connected_t;
typedef struct { uint8_t reason; } wifi_event_sta_disconnected_t;
#define WIFI_INIT_CONFIG_DEFAULT() {0}
enum { WIFI_ALL_CHANNEL_SCAN, WIFI_CONNECT_AP_BY_SIGNAL, WPA3_SAE_PWE_BOTH, WIFI_IF_STA, WIFI_STORAGE_RAM, WIFI_MODE_STA, WIFI_PS_NONE };
enum {
    WIFI_REASON_ASSOC_TOOMANY = 5, WIFI_REASON_ASSOC_LEAVE = 8, WIFI_REASON_MIC_FAILURE = 14, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT = 15,
    WIFI_REASON_BEACON_TIMEOUT = 200, WIFI_REASON_NO_AP_FOUND, WIFI_REASON_AUTH_FAIL, WIFI_REASON_HANDSHAKE_TIMEOUT = 204,
    WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210, WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD,
};
#define esp_wifi_init(how) ((void)(how), ESP_OK)
#define esp_wifi_set_storage(where) ESP_OK
#define esp_wifi_set_mode(mode) ESP_OK
#define esp_wifi_set_ps(mode) ESP_OK
#define esp_wifi_set_config(which, how) ((void)(how), ESP_OK)
#define esp_wifi_sta_get_rssi(out) (*(out) = -55, ESP_OK)
#define esp_wifi_start() ESP_OK
static esp_err_t esp_wifi_stop(void), esp_wifi_connect(void), esp_wifi_disconnect(void);
#define esp_wifi_scan_start(how, wait) ESP_FAIL
#define esp_wifi_scan_get_ap_num(out) (*(out) = 0, ESP_OK)
#define esp_wifi_scan_get_ap_records(count, out) ((void)(out), ESP_OK)
#define esp_wifi_clear_ap_list() ESP_OK
static handler_t handler;
#include "../main/network.c"

static int failures;
#define CHECK(condition) do { if (!(condition)) { ++failures; printf("line %d: %s\n", __LINE__, #condition); } } while (0)

// ---- The world ----

static struct world {
    bool away;                          // the network is not there
    bool answers_pings, internet, tells_time;
    int lost;                           // it answers all but so many of 100 pings
    bool server;                        // the panel gets through to its server
    bool taken_away;                    // the owner wants no server any more
    bool dead;                          // the known fault of the Wi-Fi chip: it is connected, but nothing gets through, not even an address
    int leaks;                          // ... but one thing in so many does. 0: nothing
    bool addresses;                     // ... but an address comes all the same
    int64_t server_clock;               // so many seconds wrong
    bool restarted;                     // the panel has just restarted for this fault
    uint8_t router;                     // the last number of its address, if not 1
} world;
enum { REAL = 1798263000, HOUR = 3600, A_DAY = 86400 };

static jmp_buf over;
static int joins;                       // so many connections were begun
static bool joined, has_line;
static int64_t joins_at, address_at, address_since, called_at, line_heard;
static int calls_failed;
static struct { esp_event_base_t base; int32_t id; char data[64]; } queue[20];
static int queued;

int64_t esp_timer_get_time(void) { return now_s * 1000000; }
esp_reset_reason_t esp_reset_reason(void) { return ESP_RST_POWERON; }
void esp_restart(void) { longjmp(over, 1); }
esp_err_t esp_timer_create(const esp_timer_create_args_t *how, esp_timer_handle_t *timer) { *timer = how->callback; return ESP_OK; }
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t after) { return ESP_OK; }
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *out) { *out = 1; return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t nvs, const char *key, void *out, size_t *size) { *(wifi_t *)out = (wifi_t){"Home", "password"}; return ESP_OK; }
esp_err_t nvs_set_blob(nvs_handle_t nvs, const char *key, const void *in, size_t size) { return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t nvs) { return ESP_OK; }
void nvs_close(nvs_handle_t nvs) {}

static esp_err_t esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size, int wait)
{
    assert(queued < 20 && size <= sizeof(queue->data));
    queue[queued].base = base, queue[queued].id = id;
    if (size) memcpy(queue[queued].data, data, size);
    ++queued;
    return ESP_OK;
}
static bool gets_through(void) { return !world.away && (!world.dead || (world.leaks && rand() % world.leaks == 0)); }
static bool comes_back(int tries) // from the internet
{
    bool good = false;
    while (tries--) good |= world.internet && gets_through() && gets_through();
    return good;
}
static void end(uint8_t reason)
{
    if (joined || joins_at) esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &(wifi_event_sta_disconnected_t){reason}, 1, 0);
    joined = has_line = false, joins_at = address_at = address_since = 0;
}
static esp_err_t esp_wifi_connect(void) { joins_at = now_s + 2, ++joins; return ESP_OK; }
static esp_err_t esp_wifi_disconnect(void) { end(WIFI_REASON_ASSOC_LEAVE); return ESP_OK; }
static esp_err_t esp_wifi_stop(void) { return esp_wifi_disconnect(); }
static esp_err_t esp_netif_get_ip_info(const char *unused, esp_netif_ip_info_t *out)
{
    *out = (esp_netif_ip_info_t){{address_since ? ESP_IP4TOADDR(192, 168, 1, 23) : 0}, {ESP_IP4TOADDR(255, 255, 255, 0)}, {ESP_IP4TOADDR(192, 168, 1, world.router + 1)}};
    return ESP_OK;
}

static void wifi_goes_on(void)
{
    if (joined && world.away) end(WIFI_REASON_BEACON_TIMEOUT);
    if (joins_at && now_s >= joins_at) {
        if (world.away) return end(WIFI_REASON_NO_AP_FOUND);
        joins_at = 0, joined = true, address_at = now_s + 1;
        esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &(wifi_event_sta_connected_t){"Home", 4, 6, WIFI_AUTH_WPA2_PSK}, sizeof(wifi_event_sta_connected_t), 0);
    } else if (address_at && now_s >= address_at) {
        address_at = now_s + 4; // it asks again and again
        if (!world.addresses && !gets_through()) return;
        address_at = 0, address_since = now_s;
        ip_event_got_ip_t got;
        esp_netif_get_ip_info(NULL, &got.ip_info);
        esp_event_post(IP_EVENT, IP_EVENT_STA_GOT_IP, &got, sizeof(got), 0);
    }
}

static void router_goes_on(void)
{
    if (pinged_at && (now_s - pinged_at) % 15 == 0) world.answers_pings && rand() % 100 >= world.lost && gets_through() ? on_answer(NULL, NULL) : on_silence(NULL, NULL);
    if (address_since && world.internet && world.tells_time && now_s % 60 == 3 && gets_through()) clock_is_ahead = REAL, on_time(NULL);
}

// As link.c does it: one line that stays, or one call after the other
static void server_goes_on(void)
{
    if (world.taken_away) return;
    network_status_t net;
    network_get_status(&net);
    if (has_line) {
        if (world.server && now_s % 60 == 0 && comes_back(4)) line_heard = now_s, network_traffic(TRAFFIC_GOOD); // it asks once a minute
        if (now_s - line_heard < 130 && address_since) return;
        has_line = false, calls_failed = 0, called_at = now_s;
    }
    if (!net.online || now_s < called_at) return;
    has_line = world.server && comes_back(1) && comes_back(1) && comes_back(1);
    network_traffic(has_line ? TRAFFIC_GOOD : comes_back(4) ? TRAFFIC_LITTLE : TRAFFIC_NONE);
    if (has_line) line_heard = now_s, network_offer_time(REAL + now_s + world.server_clock);
    ++calls_failed;
    called_at = now_s + 22 + (calls_failed > 2 ? 60 : calls_failed * 15);
}

static void good_day(bool pings) { memset(&world, 0, sizeof(world)), world.answers_pings = pings, world.internet = world.server = world.tells_time = true; }

// The panel gets its power and runs for so many seconds. The result is when it restarts by itself, or 0
static int64_t days(int seconds, void (*happens)(int second))
{
    memset(&shared, 0, sizeof(shared));
    wifi = trial = (wifi_t){0};
    busy = linked = has_address = searching = out_of_step = worked = pinged = internet_time = false;
    attempts = 0;
    started_at = next_try = quiet_until = stalled_at = doubted_at = 0;
    address = router = (esp_ip4_addr_t){0};
    ping = NULL, pinged_at = 0;
    joined = has_line = false, joins = queued = calls_failed = 0;
    joins_at = address_at = address_since = called_at = line_heard = now_s = clock_is_ahead = 0;
    network_start();
    kept.repaired = world.restarted;
    if (setjmp(over)) return now_s;
    while (++now_s <= seconds) {
        if (happens) happens((int)now_s);
        wifi_goes_on(), router_goes_on(), server_goes_on();
        poke(NULL);
        for (int i = 0; i < queued; ++i) {
            const typeof(*queue) e = queue[i];
            handler(NULL, e.base, e.id, (void *)e.data);
        }
        queued = 0;
    }
    return 0;
}

// ---- What happens meanwhile ----

static void fault_at_1h(int s) { world.dead = s >= HOUR; }
static void fault_with_address(int s) { world.dead = s >= HOUR; }
static void fault_at_once(int s) { world.dead |= address_since; }
static int away_for;                    // seconds
static void no_internet(int s) { world.internet = s < HOUR || s >= HOUR + away_for; }
static void server_taken_away(int s) // meanwhile
{
    no_internet(s);
    if (s >= HOUR + away_for - 20 && has_address && !world.taken_away) world.taken_away = true, network_traffic(TRAFFIC_GOOD); // as link.c does
}
static void no_internet_for_long(int s) { world.internet = s < HOUR; }
static void router_off(int s) { world.away = s >= HOUR && s < HOUR + 600; }
static void router_restarts(int s) // it gives no address before its radio has been on for a minute and a half
{
    world.away = s >= 2 * HOUR && s < 2 * HOUR + 30, world.dead = s >= 2 * HOUR + 30 && s < 2 * HOUR + 120;
}
static void another_network(int s) // its router answers no pings. That of the one before did, and both have the same address
{
    if (s == HOUR) world.answers_pings = false, network_join("Hotel", "password");
    router_restarts(s);
}
static void other_router(int s) // of the same network, with another address. And it answers no pings
{
    if (s == HOUR) world.answers_pings = false, world.router = 9;
    world.away = (s >= HOUR && s < HOUR + 30) || (s >= 2 * HOUR && s < 2 * HOUR + 30), world.dead = s >= 2 * HOUR + 30 && s < 2 * HOUR + 120;
}
static void router_and_server(int s) // and the server is not there any more
{
    if (s == 2 * HOUR) world.server = false;
    router_restarts(s);
}
static void router_falls_silent(int s) // from its next start on, it answers no pings
{
    if (s == 2 * HOUR) world.answers_pings = false;
    router_restarts(s);
}
static void owner_takes_another(int s) // network, just before the panel would restart for the fault
{
    world.dead = s >= HOUR && s < HOUR + 230;
    if (s == HOUR + 230) network_join("Phone", "password");
}
static void deaf_at_1h(int s) { if (s == HOUR) shared.deaf = true; } // the debug command
static void chip_silent_at_1h(int s) { if (s == HOUR) out_of_step = true; }
static void fault_soon(int s) { world.dead = s >= 100; }
static void fault_at_3h(int s) { world.dead = s >= 3 * HOUR; }
static void fault_while_choosing(int s)
{
    world.dead = s >= HOUR;
    if (s == HOUR + 60) network_choosing(true); // somebody looks at the list of networks for ten minutes
    if (s == HOUR + 660) network_choosing(false);
}
static void clock_repaired(int s) { if (s == 2 * HOUR) world.server_clock = 0; if (s == 3 * HOUR) has_line = false, called_at = 0; }
static void time_from_the_internet(int s) { world.tells_time = s > 1000; }

static bool within(int64_t second, int from, int to)
{
    if (second < from || second > to) return printf("at %lld s\n", (long long)second), false;
    return true;
}

int main(void)
{
    network_status_t net;

    for (int pings = 0; pings <= 1; ++pings) { // most routers answer them, and some never do
        // Three good days, also with a server that is off, or that this network does not let the panel reach
        good_day(pings);
        CHECK(!days(3 * A_DAY, NULL) && joins == 1);
        network_get_status(&net);
        CHECK(net.online && net.heard == pings && strstr(net.text, pings ? "router answers" : "router answers no pings"));
        CHECK(network_reaches("192.168.1.200") && !network_reaches("192.168.2.200") && !network_reaches("home.example.net"));
        good_day(pings), world.server = false;
        CHECK(!days(3 * A_DAY, NULL) && joins == 1);

        // The router was off for ten minutes
        good_day(pings);
        CHECK(!days(2 * HOUR, router_off) && joins < 20);
        network_get_status(&net);
        CHECK(net.online);

        // The fault: connecting again does not help, so the panel restarts, and that resets the chip
        good_day(pings);
        CHECK(within(days(A_DAY, fault_at_1h), HOUR + 200, HOUR + (pings ? 300 : 700)) && joins >= 2);
        good_day(pings); // it begins just after the first address, before anything has shown that this network works
        CHECK(within(days(A_DAY, fault_at_once), 200, 700));
        good_day(pings), world.addresses = true;
        CHECK(within(days(A_DAY, fault_with_address), HOUR + 200, pings ? HOUR + 300 : 2 * HOUR + 500) && joins == 2);
        good_day(pings), world.dead = world.addresses = world.restarted = true; // not even that has helped: only once an hour from then on
        CHECK(within(days(A_DAY, NULL), HOUR, HOUR + 500) && joins == 2);
        good_day(pings), world.restarted = true; // also if all is well for a moment
        CHECK(within(days(A_DAY, fault_soon), HOUR, HOUR + 900));
        good_day(pings), world.restarted = true; // but after some good hours, it is a new fault
        CHECK(within(days(A_DAY, fault_at_3h), 3 * HOUR + 200, 3 * HOUR + (pings ? 300 : 700)));
        good_day(pings); // the panel does not restart under the owner's fingers
        CHECK(within(days(A_DAY, fault_while_choosing), HOUR + 660, HOUR + 1100));
        good_day(pings), world.server = false;
        CHECK(!days(6 * HOUR, owner_takes_another) && has_address);
        for (int i = 0; i < 100; ++i) { // one thing in eight still gets through, as in BOARD.md, known fault 2, or even one in three
            good_day(pings), world.leaks = i % 4 ? 3 : 8, world.server = i % 2;
            CHECK(within(days(A_DAY, fault_at_1h), HOUR + 60, HOUR + (pings ? 1500 : 6 * HOUR)));
        }
        good_day(pings);
        CHECK(within(days(A_DAY, deaf_at_1h), HOUR + 200, HOUR + (pings ? 400 : 5000)));
        good_day(pings); // only a restart helps a chip that does not answer the panel
        CHECK(within(days(A_DAY, chip_silent_at_1h), HOUR + 180, HOUR + 185));
    }

    // Some routers have better things to do than to answer pings. While the server's messages arrive, that does not matter, and
    // without the server, names soon show the same. Only where more than half of the pings get lost, that can be too late, once
    for (int i = 0; i < 54; ++i) {
        good_day(true), world.lost = 10 + i % 9 * 10, world.server = i % 2;
        const int64_t restart = days(A_DAY, NULL);
        CHECK((!restart || (!world.server && world.lost > 50 && restart < HOUR)) && joins <= (world.server ? 1 : 6));
        if (restart) continue;
        good_day(true), world.lost = 10 + i % 9 * 10, world.server = world.lost > 50 || i % 2;
        CHECK(within(days(A_DAY, fault_at_1h), HOUR + 200, HOUR + 900));
    }

    good_day(true);
    CHECK(!days(6 * HOUR, router_falls_silent) && has_address);

    // Two calls in vain and one more, but not over the same connection. Then four names and one more, but not from the same router
    good_day(true);
    days(60, NULL);
    network_traffic(TRAFFIC_NONE), network_traffic(TRAFFIC_NONE);
    got_address(address, router);
    network_traffic(TRAFFIC_NONE);
    CHECK(shared.doubts == 1);
    for (int same = 0; same <= 1; ++same) {
        network_traffic(TRAFFIC_GOOD);
        for (int i = 0; i < 4; ++i) network_traffic(TRAFFIC_LITTLE);
        got_address(address, (esp_ip4_addr_t){router.addr + !same});
        CHECK(!shared.flows);
        network_traffic(TRAFFIC_LITTLE);
        CHECK(shared.flows == same);
    }

    // Only the internet is away. A router that answers shows that it is not the panel's fault. Without that, the panel connects
    // again, once, and after an hour it restarts
    good_day(true);
    CHECK(!days(A_DAY, no_internet_for_long) && joins == 1);
    good_day(false);
    CHECK(within(days(A_DAY, no_internet_for_long), 2 * HOUR, 2 * HOUR + 500) && joins == 2);
    for (int server = 0; server <= 1; ++server) { // without a server that is reached, only names tell that the internet is back
        for (away_for = 20; away_for < 3000; away_for += 20) {
            good_day(true), world.server = server;
            CHECK(!days(3 * HOUR, no_internet) && joins == 1);
            good_day(false), world.server = server;
            CHECK(!days(3 * HOUR, no_internet) && joins <= 2 && (away_for > 40 || joins == 1) && (away_for < 400 || joins == 2));
            good_day(false), world.server = server;
            CHECK(!days(3 * HOUR, server_taken_away) && joins <= 2);
        }
        // The router starts again, and its address comes late. That is no fault either
        for (int pings = 0; pings <= 1; ++pings) {
            good_day(pings), world.server = server;
            CHECK(!days(6 * HOUR, router_restarts) && has_address);
            good_day(pings);
            CHECK(!days(6 * HOUR, router_and_server) && has_address);
        }
        good_day(true), world.server = server;
        CHECK(!days(6 * HOUR, another_network) && has_address && !pinged);
        good_day(true), world.server = server;
        CHECK(!days(6 * HOUR, other_router) && has_address && !pinged);
    }

    // In a network that lets nobody ask for the time, the server's counts, and it can become right later
    good_day(true), world.tells_time = false, world.server_clock = -2 * A_DAY;
    days(HOUR, NULL);
    CHECK(network_time() == REAL + now_s - 2 * A_DAY);
    days(4 * HOUR, clock_repaired);
    CHECK(network_time() == REAL + now_s);
    good_day(true), world.server_clock = 500; // the internet's time wins
    days(HOUR, time_from_the_internet);
    CHECK(network_time() == REAL + now_s);
    network_offer_time(REAL);
    CHECK(network_time() == REAL + now_s);

    if (failures) return printf("%d checks failed\n", failures), 1;
    puts("watching the network: all right");
    return 0;
}
