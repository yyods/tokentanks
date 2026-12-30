#include "network.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "nvs.h"
#include "ping/ping_sock.h"

static const char *TAG = "network";
ESP_EVENT_DEFINE_BASE(NETWORK_STEP);

typedef struct { char ssid[33], password[65]; } wifi_t;

// What other tasks ask for and what they may read. Guarded by `lock`.
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    network_status_t status;
    network_found_t found[NETWORK_MOST];
    int found_count;        // -1: somebody waits for a search
    wifi_t new_wifi;        // to be tried
    network_join_t join;
    bool has_new_wifi, cancel_wanted, choosing, drop_wanted, forget_wanted;
    bool accepted;          // the new network works, so it is too late to cancel
    int silent;             // pings without an answer, minus those with one
    bool router_answers;    // it has answered at least once since we connected
    bool flows;             // since we connected, calls have shown that traffic flows
    int doubts, names;      // so many calls in a row have shown none, or only that names are told
    int64_t flowed_at;      // when it was good for the last time
    bool deaf;              // debug: ignore most of the router's answers, and what the calls show
} shared = {.status.text = "starting"};

#define LOCKED(...) do { portENTER_CRITICAL(&lock); __VA_ARGS__; portEXIT_CRITICAL(&lock); } while (0)

// Everything below belongs to the event task, and all Wi-Fi commands are sent from there. This version of
// ESP-Hosted can mix up the answers when two tasks ask at the same time, and ESP-IDF's own event handlers ask too.
static wifi_t wifi;                  // the saved network
static wifi_t trial;                 // a new one, until it has worked or failed
static int64_t trial_ends;
static network_join_t learned;       // the most that the trial has shown so far, in case it ends without a result
static bool busy, linked, has_address; // busy: connected, or trying to
static bool searching;
static bool out_of_step;             // see ASK
static bool worked;                  // traffic has flowed since the panel started
static bool pinged;                  // this router has answered a ping
static int attempts;                 // to connect, since the last success
static int64_t started_at, next_try, quiet_until, stalled_at, doubted_at; // in seconds since the start
static esp_ip4_addr_t address, router;
static esp_ping_handle_t ping;

// Survives a restart, but not a power cut. Another layout needs another mark, because an update is only a restart.
enum { MARK = 0x54494448 };
static RTC_NOINIT_ATTR struct { uint32_t mark, failed_starts, mute; bool repaired, answered; } kept;

static volatile bool internet_time;  // it has come since the start

static int64_t seconds(void) { return esp_timer_get_time() / 1000000; }

static void poke(void *unused) { esp_event_post(NETWORK_STEP, 0, NULL, 0, 0); }

static void set_text(const char *text)
{
    LOCKED(strlcpy(shared.status.text, text, sizeof(shared.status.text)));
}

void network_get_status(network_status_t *out)
{
    LOCKED(*out = shared.status);
}

// Just after the panel has connected, the signal is still 0: not measured yet
int network_signal_level(int signal) { return !signal || signal < -72 ? 1 : signal < -60 ? 2 : 3; }

const char *network_signal_text(int signal) { return (const char *[]){"weak", "good", "strong"}[network_signal_level(signal) - 1]; }

int64_t network_time(void)
{
    const int64_t now = time(NULL);
    return now > 1767225600 ? now : 0; // 1 January 2026. After a power cut the clock starts at 1970
}

void network_offer_time(int64_t now)
{
    if (internet_time || now <= 1767225600 || llabs(now - network_time()) < 5) return;
    settimeofday(&(struct timeval){.tv_sec = now}, NULL);
    ESP_LOGI(TAG, "The time has come from the server");
}

bool network_reaches(const char *address)
{
    esp_netif_ip_info_t own;
    const uint32_t there = esp_ip4addr_aton(address);
    return there && esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &own) == ESP_OK && own.ip.addr
        && !((own.ip.addr ^ there) & own.netmask.addr);
}

// ESP-Hosted waits 5 seconds for the C6. An answer that comes later is taken for the answer to the next command,
// and so on from then on. A search could crash the program that way, so there is none until a restart.
#define ASK(command) ({ \
    const int64_t begin = esp_timer_get_time(); \
    const esp_err_t answer = (command); \
    if (answer != ESP_OK && esp_timer_get_time() - begin > 4500000) out_of_step = true; \
    answer; })

// ---- Saved network ----

static void load_wifi(wifi_t *out)
{
    memset(out, 0, sizeof(*out));
    nvs_handle_t nvs;
    if (nvs_open("network", NVS_READONLY, &nvs) != ESP_OK) return;
    size_t size = sizeof(*out);
    if (nvs_get_blob(nvs, "wifi", out, &size) != ESP_OK || size != sizeof(*out)) memset(out, 0, sizeof(*out));
    nvs_close(nvs);
}

static esp_err_t save_wifi(const wifi_t *w)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("network", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(nvs, "wifi", w, sizeof(*w));
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

// ---- Choosing a network, for other tasks ----

void network_choosing(bool on)
{
    LOCKED(shared.choosing = on);
    poke(NULL);
}

void network_search(void)
{
    LOCKED(shared.found_count = shared.status.off ? 0 : -1);
    poke(NULL);
}

int network_get_found(network_found_t out[NETWORK_MOST])
{
    int count;
    LOCKED(count = shared.found_count; if (count > 0) memcpy(out, shared.found, count * sizeof(*out)));
    return count;
}

bool network_valid(const char *ssid, const char *password)
{
    if (!ssid || !password) return false;
    const size_t s = strlen(ssid), p = strlen(password);
    return s >= 1 && s <= 32 && (p == 0 || (p >= 8 && p <= 63) || (p == 64 && strspn(password, "0123456789abcdefABCDEF") == 64));
}

esp_err_t network_join(const char *ssid, const char *password)
{
    if (!network_valid(ssid, password)) return ESP_ERR_INVALID_ARG;
    LOCKED(shared.new_wifi = (wifi_t){0}; strlcpy(shared.new_wifi.ssid, ssid, sizeof(shared.new_wifi.ssid));
           strlcpy(shared.new_wifi.password, password, sizeof(shared.new_wifi.password));
           shared.has_new_wifi = !shared.status.off; shared.accepted = false; shared.join = shared.status.off ? JOIN_NO_WIFI : JOIN_RUNNING);
    poke(NULL);
    return ESP_OK;
}

bool network_cancel_join(void)
{
    bool late;
    LOCKED(late = shared.accepted;
           if (!late) { shared.cancel_wanted |= shared.join == JOIN_RUNNING; shared.join = JOIN_NONE; shared.has_new_wifi = false; });
    poke(NULL);
    return !late;
}

network_join_t network_get_join(void)
{
    network_join_t join;
    LOCKED(join = shared.join);
    return join;
}

const char *network_join_text(network_join_t result)
{
    switch (result) {
    case JOIN_DONE: return "Connected and saved.";
    case JOIN_NOT_SAVED: return "Connected, but the panel could not save this network. It will be gone after a restart.";
    case JOIN_WRONG_PASSWORD: return "The network did not accept this password. If it is right, the signal may be too weak.";
    case JOIN_NEEDS_PASSWORD: return "This network needs a password.";
    case JOIN_NEEDS_NONE: return "This network has no password, or uses a protection that the panel does not know.";
    case JOIN_NOT_FOUND: return "No network with this name answered.";
    case JOIN_UNSUPPORTED: return "The panel cannot join this kind of network.";
    case JOIN_FULL: return "This network takes no more devices.";
    case JOIN_NO_ADDRESS: return "Connected, but the router gave the panel no address.";
    case JOIN_FAILED: return "Could not connect to this network. Please try again.";
    case JOIN_NO_WIFI: return "The Wi-Fi chip does not answer. Please switch the power off and on.";
    default: return "";
    }
}

// ---- Does traffic really flow? On this board Wi-Fi once kept its address while almost nothing got through. ----

// Some routers answer no pings, or only some of them. In their networks, this counts instead. If the server cannot be reached
// there, names have to do. One or two prove nothing, because a little got through that time, too
void network_traffic(traffic_t seen)
{
    const int64_t now = seconds();
    LOCKED(if (shared.deaf) seen = TRAFFIC_NONE;
           shared.doubts = seen == TRAFFIC_NONE ? shared.doubts + 1 : 0;
           shared.names = seen == TRAFFIC_LITTLE ? shared.names + 1 : 0;
           if (seen == TRAFFIC_GOOD || shared.names >= 5) shared.flows = true, shared.flowed_at = now);
}

static void on_silence(esp_ping_handle_t session, void *unused) { LOCKED(++shared.silent); }

// One answer does not clear the alarm: when it happened, about one connection in eight still worked.
static void on_answer(esp_ping_handle_t session, void *unused)
{
    static int n;
    LOCKED(if (shared.deaf && ++n % 8) ++shared.silent; else shared.router_answers = true, shared.silent -= shared.silent > 0);
}

static void start_ping(void)
{
    esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
    ip_addr_set_ip4_u32(&config.target_addr, router.addr);
    config.count = ESP_PING_COUNT_INFINITE;
    config.interval_ms = 15000;
    config.timeout_ms = 3000;
    const esp_ping_callbacks_t callbacks = {.on_ping_success = on_answer, .on_ping_timeout = on_silence};
    if (esp_ping_new_session(&config, &callbacks, &ping) == ESP_OK) esp_ping_start(ping);
    else ping = NULL;
}

static void stop_ping(void)
{
    if (!ping) return;
    esp_ping_stop(ping);
    esp_ping_delete_session(ping);
    ping = NULL;
}

// ---- Search. The log contains no names, because most of them belong to other people. ----

// Debug: made-up networks, and made-up ends of all attempts to join, to test the Wi-Fi screen
static volatile bool fake_networks;
static volatile int fake = -1; // the reason why attempts fail, or 0 when they work, or FAKE_WAIT when they do not end
enum { FAKE_WAIT = 1000 };
static volatile bool fake_away; // the radio is asked for a name that is not there, as if the router were off
static const network_found_t samples[] = {
    {"Home", -48, NETWORK_PASSWORD}, {"Cafe guest", -57, NETWORK_OPEN}, {"University", -63, NETWORK_USER_NAME},
    {"WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", -66, NETWORK_PASSWORD}, {"\xE0\xB8\x9A\xE0\xB9\x89\xE0\xB8\xB2\xE0\xB8\x99", -71, NETWORK_PASSWORD}, // Thai
    {"MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM", -74, NETWORK_UNSUPPORTED}, {"Office", -79, NETWORK_PASSWORD}, {"Far away", -88, NETWORK_PASSWORD},
};

static network_kind_t kind_of(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN: return NETWORK_OPEN;
    case WIFI_AUTH_WPA2_PSK: case WIFI_AUTH_WPA_WPA2_PSK: case WIFI_AUTH_WPA3_PSK: case WIFI_AUTH_WPA2_WPA3_PSK:
    case WIFI_AUTH_WPA3_EXT_PSK: case WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE: return NETWORK_PASSWORD;
    case WIFI_AUTH_WPA2_ENTERPRISE: case WIFI_AUTH_WPA3_ENTERPRISE: case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA_ENTERPRISE: return NETWORK_USER_NAME;
    default: return NETWORK_UNSUPPORTED;
    }
}

static void read_found(void)
{
    static network_found_t list[NETWORK_MOST];
    uint16_t n = 0;
    int count = 0;
    ASK(esp_wifi_scan_get_ap_num(&n));
    if (n > 40) n = 40;
    wifi_ap_record_t *records = n && !out_of_step ? calloc(n, sizeof(*records)) : NULL;
    // All at once: asking one by one runs into a time limit on this C6.
    if (records && ASK(esp_wifi_scan_get_ap_records(&n, records)) == ESP_OK)
        for (int i = 0; i < n; ++i) count = add_found(list, count, (const char *)records[i].ssid, records[i].rssi, kind_of(records[i].authmode));
    else ASK(esp_wifi_clear_ap_list());
    free(records);
    if (fake_networks && count) { // a search that finds nothing still shows
        count = sizeof(samples) / sizeof(samples[0]);
        memcpy(list, samples, sizeof(samples));
    }
    ESP_LOGI(TAG, "Search: %u access points, %d networks, strongest %d dBm", n, count, count ? list[0].signal : 0);
    LOCKED(memcpy(shared.found, list, sizeof(list)); shared.found_count = count);
}

static void leave(void)
{
    ASK(esp_wifi_disconnect()); // also cuts off a search, which is reported like any other end of one
    busy = linked = has_address = false;
    // What the C6 still reports about the old connection must not be taken for news of the next. lost() shortens this
    next_try = quiet_until = seconds() + 3;
}

static void search(int64_t now)
{
    static int64_t ends;
    int count;
    LOCKED(count = shared.found_count);
    if (searching && now > ends) { // its end was not reported
        searching = false;
        LOCKED(shared.found_count = 0);
    } else if (!searching && count < 0 && !trial.ssid[0] && !out_of_step) {
        searching = ASK(esp_wifi_scan_start(NULL, false)) == ESP_OK;
        ends = now + 15;
        if (!searching && !has_address) leave(); // an attempt to connect does not allow it. In a second it works
    }
}

// ---- Stay connected ----

static esp_err_t join(const wifi_t *w, bool restart_radio)
{
    static wifi_config_t config; // not on the stack, which a crash prints into the log
    config = (wifi_config_t){.sta = {
        .scan_method = WIFI_ALL_CHANNEL_SCAN, .sort_method = WIFI_CONNECT_AP_BY_SIGNAL, .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
        .threshold.authmode = w->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN,
    }};
    memcpy(config.sta.ssid, w->ssid, strlen(w->ssid));
    if (fake_away) config.sta.ssid[0] ^= 0x80;
    memcpy(config.sta.password, w->password, strlen(w->password));
    if (fake >= 0) return fake == FAKE_WAIT ? ESP_OK : esp_event_post(NETWORK_STEP, 1 + fake, NULL, 0, 0);
    if (restart_radio) {
        ASK(esp_wifi_stop());
        ASK(esp_wifi_start());
    }
    esp_err_t err = ASK(esp_wifi_set_config(WIFI_IF_STA, &config));
    if (err == ESP_OK) err = ASK(esp_wifi_connect());
    ESP_LOGI(TAG, "Connecting%s%s: %s", w == &trial ? " to a new network" : "", restart_radio ? " after restarting the radio" : "", esp_err_to_name(err));
    return err;
}

// Ends the trial of a new network without success. The saved one stays, and it is the next to be joined.
static void give_up(network_join_t result)
{
    trial = (wifi_t){0};
    attempts = 0;
    LOCKED(if (!shared.has_new_wifi && shared.join == JOIN_RUNNING) shared.join = result);
}

// The reasons come from the driver on the C6. None of them proves a wrong password: a weak signal can end the same way.
static network_join_t meaning(int reason)
{
    switch (reason) {
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT: case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_MIC_FAILURE: return JOIN_WRONG_PASSWORD;
    case WIFI_REASON_NO_AP_FOUND: return JOIN_NOT_FOUND;
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY: return trial.password[0] ? JOIN_NEEDS_NONE : JOIN_NEEDS_PASSWORD;
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: return JOIN_UNSUPPORTED;
    case WIFI_REASON_ASSOC_TOOMANY: return JOIN_FULL;
    default: return JOIN_FAILED;
    }
}

static void lost(int reason)
{
    const bool thrown_out = linked; // when we wanted to go, leave() has cleared it
    busy = linked = has_address = false;
    quiet_until = 0;
    next_try = seconds() + 1;
    if (reason == WIFI_REASON_ASSOC_LEAVE && !thrown_out) return; // our own doing
    ESP_LOGW(TAG, "Not connected, reason %d", reason);
    if (trial.ssid[0]) {
        if (!attempts) return; // this was still the old connection
        if (meaning(reason) != JOIN_FAILED) learned = meaning(reason);
        // One failure can be bad luck. A WPA3 router can also turn the panel away because it believes that it is still there.
        if (attempts >= (reason == WIFI_REASON_AUTH_FAIL ? 3 : 2)) give_up(learned);
        return;
    }
    static const int delays[] = {1, 2, 5, 10, 20, 40, 60};
    next_try = seconds() + delays[attempts < 1 ? 0 : attempts > 7 ? 6 : attempts - 1];
    char text[96];
    snprintf(text, sizeof(text), "not connected (reason %d), trying again", reason);
    set_text(text);
}

static void got_address(esp_ip4_addr_t ip, esp_ip4_addr_t gateway)
{
    const bool same = router.addr == gateway.addr;
    has_address = true;
    address = ip;
    pinged &= same;
    router = gateway;
    char text[16];
    esp_ip4addr_ntoa(&ip, text, sizeof(text));
    // After an alarm, one answer is not enough: it takes three more answers than misses
    LOCKED(shared.silent = stalled_at ? 3 : 0; shared.router_answers = shared.flows = false; shared.doubts = 0; if (!same) shared.names = 0; strlcpy(shared.status.address, text, sizeof(text)));
    if (!trial.ssid[0]) return;
    bool wanted;
    LOCKED(wanted = shared.join == JOIN_RUNNING && !shared.has_new_wifi; shared.accepted = wanted);
    if (!wanted) return; // cancelled at the last moment: step() leaves this network
    const esp_err_t err = fake < 0 ? save_wifi(&trial) : ESP_OK;
    ESP_LOGI(TAG, "The new network works. Saving it: %s", esp_err_to_name(err));
    wifi = trial;
    trial = (wifi_t){0};
    LOCKED(strlcpy(shared.status.ssid, wifi.ssid, sizeof(shared.status.ssid));
           if (!shared.has_new_wifi) shared.join = err == ESP_OK ? JOIN_DONE : JOIN_NOT_SAVED);
}

static void on_time(struct timeval *now)
{
    internet_time = true;
    ESP_LOGI(TAG, "Clock set from the internet");
}

static void while_connected(int64_t now, bool answers, int silent, bool flows)
{
    static bool clock_started;
    static int signal;
    static int64_t signal_at;
    attempts = 0;
    if (!ping) { // just connected
        start_ping();
        signal = 0;
    }
    if (!clock_started) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.cloudflare.com"));
        config.sync_cb = on_time;
        clock_started = esp_netif_sntp_init(&config) == ESP_OK;
    }
    if (!out_of_step && (!signal || now - signal_at >= 10)) {
        signal_at = now;
        ASK(esp_wifi_sta_get_rssi(&signal));
    }
    char text[96];
    snprintf(text, sizeof(text), "connected, " IPSTR ", signal %d dBm, router %s", IP2STR(&address), signal,
             answers ? (silent ? "silent" : "answers") : flows ? "answers no pings" : "not heard yet");
    set_text(text);
    LOCKED(shared.status.signal = signal);
}

// Runs once a second and after every event that matters.
static void step(void)
{
    static bool was_online;
    const int64_t now = seconds();
    if (!started_at) {
        ESP_ERROR_CHECK(esp_wifi_start());
        started_at = now;
        kept.answered = true;
        return;
    }
    bool has_new, cancel, choosing, drop, forget, answers, flows, alive;
    int silent, doubts;
    LOCKED(has_new = shared.has_new_wifi; if (has_new) trial = shared.new_wifi; shared.new_wifi = (wifi_t){0}; shared.has_new_wifi = false;
           cancel = shared.cancel_wanted; shared.cancel_wanted = false; drop = shared.drop_wanted; shared.drop_wanted = false;
           forget = shared.forget_wanted; shared.forget_wanted = false;
           choosing = shared.choosing; answers = shared.router_answers; flows = shared.flows; doubts = shared.doubts;
           alive = has_address && flows && now - shared.flowed_at < 100; // the server's messages arrive, at least one a minute, or names do
           if (alive) shared.silent = 0; // whatever the pings say
           silent = shared.silent);

    if (has_new) {
        has_address = linked = false;
        learned = JOIN_FAILED;
        attempts = 0;
        next_try = quiet_until; // mostly long ago, so at once
        trial_ends = now + 60;
        stalled_at = doubted_at = 0;
        pinged = false;
    } else if (trial.ssid[0] && (cancel || now > trial_ends)) {
        leave();
        give_up(cancel ? JOIN_NONE : learned);
    }
    if (drop && fake >= 0) lost(WIFI_REASON_BEACON_TIMEOUT); // a made-up end of a made-up connection
    else if (drop) ASK(esp_wifi_disconnect());
    if (forget) {
        wifi = (wifi_t){0};
        ESP_LOGI(TAG, "Forgetting the saved network: %s", esp_err_to_name(save_wifi(&wifi)));
        LOCKED(shared.status.ssid[0] = '\0');
        leave();
    }

    // The C6 has survived the start of its radio. ESP-Hosted can take 40 seconds to notice that it has not.
    if (now - started_at > 90) kept.failed_starts = 0;
    pinged |= has_address && answers; // without an address, that is about the network before
    if (has_address && !pinged && !out_of_step) stalled_at = 0; // it has come after all, and this router shows nothing more. The calls do
    if (has_address && (answers ? !silent : flows && !doubts)) {
        worked = true;
        doubted_at = 0;
        if (!out_of_step) stalled_at = 0;
    }
    if (worked && !stalled_at && !doubted_at && now - started_at > 3600) kept.repaired = false;
    if (out_of_step && !stalled_at) stalled_at = now;
    // Reconnecting is cheap, but only a restart resets the C6 as well. If one did not help, the next comes after an hour.
    // Nor does it come sooner when only the internet may be away
    const int64_t wrong_since = stalled_at ? stalled_at : doubted_at;
    if (wrong_since && (!choosing || out_of_step) && now - wrong_since > (stalled_at && !kept.repaired ? 180 : 3600)) {
        ESP_LOGE(TAG, "%s: restarting the panel", out_of_step ? "The Wi-Fi chip did not answer" : "Still no traffic after reconnecting");
        kept.repaired = true;
        esp_restart();
    }
    const bool silence = answers && silent >= 4; // a minute without an answer from a router that used to answer
    const bool doubt = !answers && doubts >= 3 && !doubted_at && !stalled_at; // some never do. Then this is all that shows it
    if (has_address && (silence || doubt)) {
        ESP_LOGW(TAG, "Connected, but %s: reconnecting", silence ? "the router stopped answering" : "nothing comes from the internet");
        set_text("no traffic, connecting again");
        if (silence && !stalled_at) stalled_at = now;
        if (doubt) doubted_at = now, worked = true, linked = false; // if it gets no address any more, it is the fault after all
        has_address = false;
        attempts = 0;
        next_try = now;
    }

    const wifi_t *w = trial.ssid[0] ? &trial : &wifi;
    if (has_address) {
        while_connected(now, answers, silent, flows);
    } else {
        stop_ping();
        if (!w->ssid[0]) {
            set_text("no network saved");
        } else if (now >= next_try && !searching && (w == &trial || !choosing)) {
            if (busy) {
                // No address, although this network has worked before: that can be the same fault as above
                if (linked && worked && w == &wifi && !stalled_at) stalled_at = now;
                leave();
            } else {
                busy = join(w, attempts && attempts % 3 == 0) == ESP_OK;
                ++attempts;
                next_try = now + (busy ? 40 : 5); // 40: in case no event ever arrives
            }
        }
    }
    search(now);
    if (out_of_step) set_text("the Wi-Fi chip did not answer, the panel restarts");
    LOCKED(shared.status.online = has_address; shared.status.heard = has_address && answers; shared.status.ready = !out_of_step);
    if (has_address != was_online) ESP_LOGI(TAG, "%s", has_address ? "Online" : "Offline");
    was_online = has_address;
}

static void on_event(void *unused, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        static int cut_off;
        searching = false;
        if (((const wifi_event_sta_scan_done_t *)data)->status && cut_off < 2) { // something stopped it: search again
            ++cut_off;
            ASK(esp_wifi_clear_ap_list());
        } else {
            cut_off = 0;
            read_found();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *event = data;
        const char *wanted = trial.ssid[0] ? trial.ssid : wifi.ssid;
        linked = busy && event->ssid_len == strlen(wanted) && !memcmp(event->ssid, wanted, event->ssid_len);
        ESP_LOGI(TAG, "Joined on channel %d, security %d. %s", event->channel, event->authmode,
                 linked ? "Waiting for an address" : "But nobody wants this any more: leaving");
        // A network can have several access points, and then the C6 can go on although it was told to stop.
        if (!linked) leave();
        else if (trial.ssid[0]) learned = JOIN_NO_ADDRESS, trial_ends = seconds() + 30; // enough even for a slow router
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        lost(((const wifi_event_sta_disconnected_t *)data)->reason);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        if (linked) got_address(event->ip_info.ip, event->ip_info.gw);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        if (fake < 0) has_address = false; // a made-up connection has no real address
    } else if (base == NETWORK_STEP && id == 1) { // from here on: debug
        got_address((esp_ip4_addr_t){ESP_IP4TOADDR(192, 0, 2, 7)}, (esp_ip4_addr_t){ESP_IP4TOADDR(192, 0, 2, 1)});
    } else if (base == NETWORK_STEP && id > 1) {
        lost(id - 1);
    } else if (base != NETWORK_STEP) {
        return;
    }
    step();
}

// ---- Debug ----

// If the first data from the C6 does not arrive, ESP-Hosted resets the C6 every 11 seconds for 19 minutes, but never begins the
// connection anew. Only a restart helps, because it resets the whole main chip, too (app_main.c, and BOARD.md, known fault 10).
// Normally the C6 is ready after 6 seconds.
static void look_after_start(void *unused)
{
    if (shared.status.ready) return;
    ESP_LOGE(TAG, "The Wi-Fi chip is not ready after 15 seconds: restarting the panel");
    esp_unregister_shutdown_handler((shutdown_handler_t)esp_wifi_stop); // as in network_restart_panel()
    esp_restart();
}

// Holds the C6 in reset, as if it were broken: "mute" asks for it at each start from the next on. "mute once" does it only at
// the next one, in the few milliseconds before the C6 introduces itself. Then the driver waits for that for 19 minutes.
static void mute_c6(void *unused) { gpio_set_level(CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE, 0); }

#if CONFIG_TOKENTANKS_DEBUG
// Takes data and throws it away, to test the display while Wi-Fi is busy (board.py traffic).
static void sink_task(void *unused)
{
    enum { SIZE = 32768 };
    const struct sockaddr_in own = {.sin_family = AF_INET, .sin_port = htons(5001)};
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    uint8_t *data = heap_caps_malloc(SIZE, MALLOC_CAP_SPIRAM);
    if (s >= 0 && data && bind(s, (const struct sockaddr *)&own, sizeof(own)) == 0 && listen(s, 1) == 0) for (;;) {
        const int c = accept(s, NULL, NULL);
        while (c >= 0 && recv(c, data, SIZE, 0) > 0) {}
        if (c >= 0) close(c);
        else vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGE(TAG, "No data sink");
    vTaskDelete(NULL);
}
#endif

// ---- Start ----

// Another device in the network can have the panel's name already. Then the panel becomes tokentanks-2
static void on_name(const char *name, void *unused) { LOCKED(strlcpy(shared.status.name, name, sizeof(shared.status.name))); }

// In its own task, because a C6 that never gets ready keeps esp_wifi_init() waiting for minutes. A C6 that does
// not answer, or stops when its radio starts, makes ESP-Hosted restart the whole panel within seconds, again and
// again. After three such starts the panel goes on without Wi-Fi until its power is switched off and on.
// But if the C6 had answered and then the program crashed, the program is to blame. After five crashes in a row, update_start()
// goes back to the version before, and that one needs its Wi-Fi. So here it takes one more.
static void begin_wifi(void *unused)
{
    if (kept.mark != MARK || esp_reset_reason() == ESP_RST_POWERON) kept = (typeof(kept)){.mark = MARK};
    const uint32_t most = kept.answered && esp_reset_reason() != ESP_RST_SW ? 6 : 3;
    kept.answered = false;
    if (kept.failed_starts >= most) {
        ESP_LOGE(TAG, "Going on without Wi-Fi after %u starts that ended early", (unsigned)most);
        set_text("Wi-Fi chip silent: switch the power off and on");
        LOCKED(shared.status.off = true);
        vTaskDelete(NULL);
    }
    ++kept.failed_starts;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_set_hostname(esp_netif_create_default_wifi_sta(), "tokentanks");
    // http://tokentanks.local (M-3). From here on it follows the connection by itself, and sends no Wi-Fi commands
    esp_err_t err = mdns_init();
    if (err == ESP_OK) err = mdns_register_hostname_changed_callback(on_name, NULL);
    if (err == ESP_OK) err = mdns_hostname_set("tokentanks");
    if (err == ESP_OK) err = mdns_service_add("TokenTanks", "_http", "_tcp", 80, NULL, 0);
    if (err != ESP_OK) ESP_LOGW(TAG, "Nobody will find tokentanks.local: %s", esp_err_to_name(err));
    const wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&(esp_timer_create_args_t){.callback = look_after_start, .name = "Wi-Fi chip"}, &timer));
    ESP_ERROR_CHECK(esp_timer_start_once(timer, 15000000));
    if (kept.mute) { // ESP-Hosted resets the C6 now and then gives it a second to start
        ESP_ERROR_CHECK(esp_timer_create(&(esp_timer_create_args_t){.callback = mute_c6, .name = "mute"}, &timer));
        ESP_ERROR_CHECK(esp_timer_start_once(timer, kept.mute % 10000 * 1000ULL));
        if (kept.mute > 1000) kept.mute = kept.mute > 10000 ? kept.mute - 10000 : 0;
    }
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)); // keep nothing on the C6
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    // The panel always has power. While the radio saved some, 129 of 719 pings got lost, in phases of up to a minute (BOARD.md).
    if (esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK) ESP_LOGW(TAG, "The radio goes on saving power");
    // Its software is too old to answer the question for its version, and each try costs 5 seconds.
    load_wifi(&wifi);
    if (wifi.ssid[0]) set_text("connecting");
    LOCKED(strlcpy(shared.status.ssid, wifi.ssid, sizeof(wifi.ssid)));

    // After ESP-IDF's own handlers, so that they run first.
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(NETWORK_STEP, ESP_EVENT_ANY_ID, on_event, NULL));
    // From here on, only the event task sends commands, starting with esp_wifi_start().
    const esp_timer_create_args_t tick = {.callback = poke, .name = "network"};
    ESP_ERROR_CHECK(esp_timer_create(&tick, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 1000000));
#if CONFIG_TOKENTANKS_DEBUG
    xTaskCreate(sink_task, "sink", 3072, NULL, 3, NULL);
#endif
    vTaskDelete(NULL);
}

void network_count_anew(void) { kept.failed_starts = 0; }

void network_restart_panel(void)
{
    network_count_anew();
    // Before the C6 listens, telling it to stop would crash ESP-Hosted. Its own restart leaves that out, too.
    if (!shared.status.ready) esp_unregister_shutdown_handler((shutdown_handler_t)esp_wifi_stop);
    esp_restart();
}

void network_start(void)
{
    // The clock goes on after a crash, but by then it can be wrong by minutes. A planned restart corrects it before.
    if (esp_reset_reason() != ESP_RST_SW) settimeofday(&(struct timeval){0}, NULL);
    xTaskCreate(begin_wifi, "network", 6144, NULL, 4, NULL);
}

const char *network_command(const char *line)
{
    if (!strcmp(line, "scan")) network_search();
    else if (!strcmp(line, "drop")) LOCKED(shared.drop_wanted = true);
    else if (!strcmp(line, "forget")) LOCKED(shared.forget_wanted = true);
    else if (!strcmp(line, "deaf on")) LOCKED(shared.deaf = true);
    else if (!strcmp(line, "deaf off")) LOCKED(shared.deaf = false);
    else if (!strcmp(line, "mute") || !strcmp(line, "mute once") || !strcmp(line, "mute later")) {
        const bool later = !strcmp(line, "mute later");
        kept.mute = later ? 21252 : line[4] ? 1252 : 600; // milliseconds after the start, and 10000 more for each further start
        if (!later) network_restart_panel();
    }
    else if (!strcmp(line, "fake networks")) fake_networks = true;
    else if (!strcmp(line, "fake off")) fake = -1, fake_networks = fake_away = false;
    else if (!strcmp(line, "fake away")) fake_away = true;
    else if (!strcmp(line, "fake wait")) fake = FAKE_WAIT;
    else if (!strncmp(line, "fake ", 5)) fake = atoi(line + 5);
    else return NULL;
    poke(NULL);
    return "ok";
}
