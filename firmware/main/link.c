#include "link.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>

#include "accounts.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/sockets.h"
#include "network.h"
#include "server.h"

static const char *TAG = "link";

// Seconds. The reporter says something once a minute (reporter/run.go). After SILENT, the line has died without a word, for
// example because a router on the way has started again
enum { GREETS = 30, SILENT = 130, LASTED = 60, OFFERED = 600 };

static SemaphoreHandle_t mutex; // guards these three
static link_status_t status;
static whereabouts_t offer;
static int64_t offered_at;

static volatile bool told;     // the setup command has named the server that the panel knows already
static TaskHandle_t task;
static unsigned lines;          // so many were open since the start

#define LOCKED(...) do { xSemaphoreTake(mutex, portMAX_DELAY); __VA_ARGS__; xSemaphoreGive(mutex); } while (0)

static int64_t seconds(void) { return esp_timer_get_time() / 1000000; }

void link_get_status(link_status_t *out) { LOCKED(*out = status); }

const char *link_text(link_state_t state)
{
    return (const char *[]){
        "none", "The panel is calling it.", "connected", "The panel has no internet here.",
        "Nobody answers. It is off, or this network blocks the way.",
        "Another computer answers in its place, or its key is new.", "It does not let the panel in.", "The reporter does not run there.",
    }[state];
}

static void set_state(link_state_t state)
{
    bool news;
    LOCKED(news = state != status.state;
           if (news && (state == LINK_OPEN || status.state == LINK_OPEN || status.state == LINK_NONE)) status.since = seconds();
           status.state = state);
    if (news) ESP_LOGI(TAG, "%s", link_text(state));
}

// ---- Which server ----

static bool same_server(const whereabouts_t *a, const whereabouts_t *b) { return !strcmp(a->key, b->key) && !strcmp(a->user, b->user); }

bool link_offer(const whereabouts_t *there)
{
    settings_t now;
    settings_get(&now);
    const bool known = now.server.host[0] && same_server(&now.server, there); // its key proves that, wherever it is now
    if (known) settings_set_server(there), told = true;
    else LOCKED(offer = *there; offered_at = seconds());
    return !known;
}

bool link_offered(whereabouts_t *out)
{
    LOCKED(if (offer.host[0] && seconds() - offered_at > OFFERED) offer.host[0] = '\0'; *out = offer);
    return out->host[0];
}

void link_decide(const whereabouts_t *there, bool yes)
{
    if (yes) settings_set_server(there);
    LOCKED(if (!memcmp(&offer, there, sizeof(offer))) offer.host[0] = '\0';
           if (yes && status.state != LINK_OPEN) status.state = LINK_CALLING, status.since = seconds()); // whatever was wrong with the one before
}

// ---- A connection ----

// Connects to an address, and does not wait longer than so many seconds. -1: nobody answers there
static int dial(const char *name, uint16_t port, int most)
{
    struct addrinfo *found = NULL;
    if (getaddrinfo(name, NULL, &(struct addrinfo){.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, &found) || !found) return -1;
    struct sockaddr_in there = *(const struct sockaddr_in *)found->ai_addr;
    freeaddrinfo(found);
    there.sin_port = htons(port);
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    fcntl(s, F_SETFL, O_NONBLOCK);
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    int err = 0;
    if ((!connect(s, (const struct sockaddr *)&there, sizeof(there)) || errno == EINPROGRESS)
        && select(s + 1, NULL, &set, NULL, &(struct timeval){.tv_sec = most}) == 1
        && !getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &(socklen_t){sizeof(err)}) && !err) return s;
    closesocket(s);
    return -1;
}

#if CONFIG_TOKENTANKS_DEBUG
// For tests with made-up accounts: the panel does not call. It waits for tools\test_server.py on a computer, which leads this
// connection to a server there
static int wait_for_test(uint16_t port)
{
    static int door = -1;
    if (door < 0) {
        const struct sockaddr_in here = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY)};
        door = socket(AF_INET, SOCK_STREAM, 0);
        if (door >= 0 && (bind(door, (const struct sockaddr *)&here, sizeof(here)) || listen(door, 1))) closesocket(door), door = -1;
        if (door < 0) return -1;
    }
    fd_set set;
    FD_ZERO(&set);
    FD_SET(door, &set);
    return select(door + 1, &set, NULL, NULL, &(struct timeval){.tv_sec = 5}) == 1 ? accept(door, NULL, NULL) : -1;
}
#endif

static opened_t open_at(const char *name, uint16_t port, int most, const whereabouts_t *there, const char *secret)
{
#if CONFIG_TOKENTANKS_DEBUG
    const int s = accounts_sandbox() && !strcmp(name, "test") ? wait_for_test(port) : dial(name, port, most);
#else
    const int s = dial(name, port, most);
#endif
    if (s < 0) return LINE_LOST;
    fcntl(s, F_SETFL, O_NONBLOCK); // the library waits by itself
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int));
    const opened_t opened = line_open(s, there->user, there->key, secret);
    if (opened != LINE_OPEN) ESP_LOGW(TAG, "No line: %d %s", opened, line_problem());
    return opened;
}

// In the server's own network, its name on the internet often leads nowhere. So the panel first tries the address there, if
// it is in such a network itself. In another one of the same kind, somebody else can have that address
static opened_t open_line(const whereabouts_t *there, const char *secret)
{
    opened_t opened = LINE_LOST;
    if (there->local[0] && network_reaches(there->local)) opened = open_at(there->local, there->local_port, 3, there, secret);
    const bool inside = opened == LINE_OPEN || opened == LINE_DENIED; // it was the right one
    LOCKED(status.inside = inside);
    return inside ? opened : open_at(there->host, there->port, 15, there, secret);
}

// Does the name service tell a name, now? lwIP would tell an answer that it has kept, and that proves nothing. To make it forget
// them can stop the clock for good, because a question of the clock's that is under way then never gets an answer. So the panel
// asks by itself (RFC 1035), for a name that it needs anyway
static bool names_are_told(void)
{
    static const uint8_t question[] = {'T', 'T', 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 4, 'p', 'o', 'o', 'l', 3, 'n', 't', 'p', 3, 'o', 'r', 'g', 0, 0, 1, 0, 1};
    bool told = false;
    for (uint8_t i = 0; i < 4 && !told; ++i) { // the first two that this network has named, each of them twice
        const ip_addr_t service = *dns_getserver(i % 2);
        if (!IP_IS_V4_VAL(service) || ip_addr_isany_val(service)) continue;
        const struct sockaddr_in there = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = ip_2_ip4(&service)->addr};
        const int s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) return false;
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        uint8_t said[12]; // the beginning of an answer. Its bytes 6 and 7 say how much is known about the name
        told = !connect(s, (const struct sockaddr *)&there, sizeof(there)) && send(s, question, sizeof(question), 0) == sizeof(question)
            && select(s + 1, &set, NULL, NULL, &(struct timeval){.tv_sec = 2}) == 1 && recv(s, said, sizeof(said), 0) == sizeof(said)
            && said[6] + said[7];
        closesocket(s);
    }
    return told;
}

// ---- What is said ----

static bool read_greeting(const char *line)
{
    long long time = 0;
    if (sscanf(line, "TokenTanks 1 %lld", &time) != 1) return false; // something that a shell there says
    network_offer_time(time); // some networks let nobody ask for the time
    return true;
}

static bool answer(char *line)
{
    char out[8];
    const bool report = !strncmp(line, "usage ", 6), hello = !strncmp(line, "computer ", 9);
    const int n = snprintf(out, sizeof(out), "%d\n", report || hello ? server_take(report, strchr(line, ' ') + 1, true) : 404);
    return line_write(out, (size_t)n);
}

// Has the owner chosen another server, or is the panel in another network now?
static bool moved_on(const whereabouts_t *there, const char *address)
{
    settings_t now;
    network_status_t net;
    settings_get(&now);
    network_get_status(&net);
    return memcmp(&now.server, there, sizeof(*there)) || (net.online && strcmp(net.address, address));
}

// The reporter sends lines, and the panel answers each with one. Until the line is closed
static link_state_t talk(const whereabouts_t *there, const char *address)
{
    char line[2048], piece[512]; // the longest message has about 1 kB
    size_t length = 0;
    bool greeted = false;
    int64_t until = seconds() + GREETS; // the next line has to come
    while (seconds() <= until && !moved_on(there, address)) {
        const int n = line_read(piece, sizeof(piece), 200);
        if (n < 0) break;
        for (int i = 0; i < n; ++i) {
            if (piece[i] != '\n') {
                if (length < sizeof(line) - 1) line[length++] = piece[i];
                continue;
            }
            line[length] = '\0', length = 0;
            network_traffic(TRAFFIC_GOOD);
            if (greeted) {
                if (!answer(line)) return LINK_CALLING;
                until = seconds() + SILENT;
            } else if (!strncmp(line, "problem ", 8)) return LINK_SILENT;
            else if (read_greeting(line)) greeted = true, until = seconds() + SILENT, ++lines, set_state(LINK_OPEN);
        }
    }
    return greeted ? LINK_CALLING : LINK_SILENT;
}

static link_state_t call(const whereabouts_t *there, const char *secret, const char *address)
{
    strong_random_begin();
    const bool ready = line_init();
    strong_random_end();
    const opened_t opened = ready ? open_line(there, secret) : LINE_LOST;
    const traffic_t traffic = opened != LINE_LOST ? TRAFFIC_GOOD : names_are_told() ? TRAFFIC_LITTLE : TRAFFIC_NONE;
    network_traffic(traffic);
    if (traffic == TRAFFIC_NONE) return LINK_CUT_OFF;
    if (opened != LINE_OPEN) return opened == LINE_OTHER ? LINK_OTHER : opened == LINE_DENIED ? LINK_DENIED : LINK_FAR;
    const link_state_t ended = talk(there, address);
    line_close();
    if (line_problem()[0]) ESP_LOGW(TAG, "The line has ended: %s", line_problem());
    return ended;
}

// ---- When ----

// So many seconds until the next attempt. A server that counts them must not take the panel for an attacker: some shut an
// address out after five that were turned down within ten minutes
enum { SHUT_OUT = 600, TOLD = 180 };        // TOLD: if the owner has repaired something there. Their command waits for 5 minutes
static int pause_after(link_state_t ended, int failures)
{
    if (ended == LINK_OTHER || ended == LINK_DENIED) return SHUT_OUT;
    return failures > 2 ? 60 : failures * 15;
}

// The panel makes its own key, once
static void keep_key(char secret[SECRET])
{
    char now[SECRET], public_key[PUBLIC];
    if (!settings_secret(now)) {
        strong_random_begin();
        const bool made = line_init() && line_new_secret(now);
        strong_random_end();
        if (!made) return;
        settings_set_secret(now);
    }
    if (!strcmp(now, secret)) return;
    strcpy(secret, now);
    if (!line_public(secret, public_key)) public_key[0] = '\0';
    LOCKED(strcpy(status.public_key, public_key));
}

static void link_task(void *unused)
{
    settings_t now;
    whereabouts_t there = {0};
    char secret[SECRET] = "";
    network_status_t net;
    char address[sizeof(net.address)] = ""; // the panel's own, at the last attempt
    link_state_t ended = LINK_NONE;
    int failures = 0;
    int64_t start = 0, again = 0;
    for (;;) {
        keep_key(secret);
        settings_get(&now);
        network_get_status(&net);
        if (memcmp(&now.server, &there, sizeof(there))) {
            there = now.server, address[0] = '\0';
            accounts_logins(NULL); // the other one tells of its own
            set_state(there.host[0] ? LINK_CALLING : LINK_NONE);
            if (!there.host[0]) network_traffic(TRAFFIC_GOOD); // nobody calls any more, so nothing else would end a doubt
        }
        if (!net.online) address[0] = '\0'; // as soon as it is back, the panel calls at once
        else if (strcmp(address, net.address)) strcpy(address, net.address), failures = 0, again = 0;
        if (told) {
            told = false;
            if (again > start + TOLD) again = start + TOLD;
        }
        if (!net.online || !there.host[0] || seconds() < again) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        start = seconds();
        ended = call(&there, secret, address);
        failures = ended == LINK_CALLING && seconds() - start > LASTED ? 0 : failures + 1;
        again = seconds() + pause_after(ended, failures);
        settings_get(&now);
        if (!memcmp(&now.server, &there, sizeof(there))) set_state(ended); // otherwise it says nothing about the one that counts now
    }
}

void link_start(void)
{
    mutex = xSemaphoreCreateMutex();
    assert(mutex);
    // It never writes to flash, so its stack can be in the PSRAM. The library needs about 18 kB of it
    if (xTaskCreateWithCaps(link_task, "link", 40960, NULL, 2, &task, MALLOC_CAP_SPIRAM) != pdPASS) ESP_LOGE(TAG, "No memory for it");
}

const char *link_command(const char *line)
{
    if (strcmp(line, "link")) return NULL;
    link_status_t now;
    link_get_status(&now);
    printf("@%s For %lld s, %u lines so far, %u bytes of its stack never used\n", link_text(now.state), (long long)(seconds() - now.since), lines,
           task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0);
    return "ok";
}
