#include "server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>

#include "accounts.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "light.h"
#include "link.h"
#include "lwip/sockets.h"
#include "mbedtls/md.h"
#include "network.h"
#include "page.h"
#include "programs.h"
#include "report.h"
#include "settings.h"
#include "update.h"

static const char *TAG = "server";

static httpd_handle_t server;
static TaskHandle_t task;       // of this server. The one in programs.c has the same name
static unsigned denied, malformed;
static tries_t *tries;          // of PINs, one for each last number of an address

static SemaphoreHandle_t taking; // lets one message in after the other

static int64_t milliseconds(void) { return esp_timer_get_time() / 1000; }

void server_init(void)
{
    taking = xSemaphoreCreateMutex();
    tries = heap_caps_calloc(256, sizeof(*tries), MALLOC_CAP_SPIRAM);
    assert(taking && tries);
}

// ---- What a computer says, over HTTP or through the owner's server

static int answer_report(const char *message)
{
    report_t report;
    if (!read_report(message, panel_time(), &report)) {
        ++malformed;
        ESP_LOGW(TAG, "A report that cannot be read, %u bytes", (unsigned)strlen(message));
        return 400;
    }
    switch (accounts_report(&report)) {
    case MISFIT: return 422;
    case FULL: return 409;
    case LATER: return 503;
    default: return 204;
    }
}

static int answer_hello(const char *message, bool from_server)
{
    static hello_t hello;
    if (!read_hello(message, &hello)) {
        ++malformed;
        return 400;
    }
    if (accounts_sandbox() && hello.computer[0] != 'x') return 503;
    if (from_server) accounts_logins(hello.logins);
    return 204;
}

int server_take(bool report, const char *message, bool from_server)
{
    if (!panel_time()) return 503; // all rules need the time
    xSemaphoreTake(taking, portMAX_DELAY);
    const int status = report ? answer_report(message) : answer_hello(message, from_server);
    xSemaphoreGive(taking);
    return status;
}

// ---- HTTP

static bool same(const char *given, const char *wanted)
{
    const size_t length = strlen(wanted);
    if (!length || strlen(given) != length) return false;
    unsigned different = 0; // takes equally long wherever the first difference is
    for (size_t i = 0; i < length; ++i) different |= (unsigned char)given[i] ^ (unsigned char)wanted[i];
    return !different;
}

static settings_t settings; // a copy. The server has one task
static char body[1025];

static esp_err_t answer(httpd_req_t *req, const char *status)
{
    httpd_resp_set_status(req, status);
    const esp_err_t err = httpd_resp_send(req, NULL, 0);
    return req->content_len < sizeof(body) ? err : ESP_FAIL; // ends the connection, instead of waiting for a body of any size
}

// Reads the message into body, before the key or the PIN is checked: the server throws away one that nobody reads, in many
// small pieces. False: the other side is gone or too slow
static bool read_body(httpd_req_t *req)
{
    size_t length = 0;
    while (length < req->content_len && req->content_len < sizeof(body)) {
        const int n = httpd_req_recv(req, body + length, req->content_len - length);
        if (n <= 0) return false;
        length += (size_t)n;
    }
    body[length] = '\0';
    return true;
}

// Reads a computer's message and checks its key. False: *result is what the handler returns.
static bool receive(httpd_req_t *req, esp_err_t *result)
{
    static const char scheme[] = "Bearer ";
    char given[sizeof(scheme) + sizeof(settings.key)];
    *result = ESP_FAIL; // closes the connection
    if (!read_body(req)) return false;
    settings_get(&settings);
    if (httpd_req_get_hdr_value_str(req, "Authorization", given, sizeof(given)) == ESP_OK && !strncmp(given, scheme, sizeof(scheme) - 1)
        && same(given + sizeof(scheme) - 1, settings.key)) return true;
    ++denied;
    ESP_LOGW(TAG, "A message with a wrong device key, or none");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Bearer");
    *result = answer(req, "401 Unauthorized");
    return false;
}

// A computer asks this before it hands over the device key or a report. In another network, another device can have the
// panel's address, but it cannot solve the riddle.
static esp_err_t on_proof(httpd_req_t *req)
{
    if (!read_body(req)) return ESP_FAIL;
    char riddle[65], text[80] = "{\"proof\":\"";
    if (!read_riddle(body, riddle)) return answer(req, "400 Bad Request");
    settings_get(&settings);
    uint8_t sum[32];
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)settings.key, strlen(settings.key),
                        (const uint8_t *)riddle, strlen(riddle), sum)) return ESP_FAIL;
    size_t n = strlen(text);
    for (size_t i = 0; i < sizeof(sum); ++i) n += (size_t)snprintf(text + n, sizeof(text) - n, "%02x", sum[i]);
    snprintf(text + n, sizeof(text) - n, "\"}");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, text);
}

// "tokentanks-reporter server NAME" asks for the panel's public key, brings it to that server, and tells the panel where that is
static esp_err_t on_server(httpd_req_t *req)
{
    esp_err_t result;
    if (!receive(req, &result)) return result;
    static whereabouts_t there;
    static link_status_t now;
    link_get_status(&now);
    if (!read_whereabouts(body, &there)) return answer(req, "400 Bad Request");
    if (update_on_trial()) return answer(req, "409 Conflict"); // nothing is saved now
    if (!now.public_key[0]) return answer(req, "503 Service Unavailable");
    const bool asks = there.host[0] ? link_offer(&there) : link_offered(&there);
    char text[256];
    snprintf(text, sizeof(text), "{\"key\":\"%s\",\"asks\":%s,\"inside\":%s,\"problem\":\"%s\"}", now.public_key, asks ? "true" : "false",
             now.inside ? "true" : "false", now.state > LINK_OPEN ? link_text(now.state) : "");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t on_message(httpd_req_t *req) // a report, or a computer says that it is there
{
    esp_err_t result;
    if (!receive(req, &result)) return result;
    switch (server_take(strstr(req->uri, "usage"), body, false)) {
    case 204: return answer(req, "204 No Content");
    case 409: return answer(req, "409 Conflict");
    case 422: return answer(req, "422 Unprocessable Content");
    case 503: return answer(req, "503 Service Unavailable");
    default: return answer(req, "400 Bad Request");
    }
}

// ---- The settings page ----

static esp_err_t on_page(httpd_req_t *req)
{
    extern const char page[] asm("_binary_page_html_gz_start"), end[] asm("_binary_page_html_gz_end");
    if (req->content_len) return ESP_FAIL; // a message that belongs nowhere, of any size
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store"); // a new version can have a new page. With "no-cache", "back" and restored tabs show the old one
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "connect-src 'self'; img-src data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
    return httpd_resp_send(req, page, end - page);
}

static esp_err_t explain(httpd_req_t *req, const char *status, const char *problem)
{
    char text[160];
    snprintf(text, sizeof(text), "{\"problem\":\"%s\"}", problem);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    const esp_err_t err = httpd_resp_sendstr(req, text);
    return req->content_len < sizeof(body) ? err : ESP_FAIL;
}

static bool pin_is_right(httpd_req_t *req, esp_err_t *result)
{
    struct sockaddr_in6 from = {0}; // the server gives IPv4 addresses this form, too
    getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&from, &(socklen_t){sizeof(from)});
    tries_t *const device = &tries[((const uint8_t *)&from.sin6_addr)[15]];
    if (!may_try(device, milliseconds())) {
        *result = explain(req, "429 Too Many Requests", "Too many wrong PINs. Try again in a minute.");
        return false;
    }
    char given[16] = "";
    httpd_req_get_hdr_value_str(req, "X-Pin", given, sizeof(given));
    settings_get(&settings);
    const bool right = same(given, settings.pin);
    if (given[0]) count_try(device, right, milliseconds()); // a page that is just being opened has none yet
    if (right) return true;
    if (given[0]) ESP_LOGW(TAG, "%d wrong PINs in a row", device->wrong);
    *result = explain(req, "401 Unauthorized", "That is not the PIN on the panel.");
    return false;
}

static esp_err_t send_state(httpd_req_t *req)
{
    static accounts_t accounts;
    static seen_t computers[SEEN];
    static update_t update;
    network_status_t net;
    link_status_t link;
    link_get_status(&link);
    accounts_get(&accounts);
    accounts_computers(computers);
    settings_get(&settings);
    network_get_status(&net);
    update_get(&update);
    char *const text = page_state(&(page_state_t){.accounts = &accounts, .computers = computers, .settings = &settings, .address = net.address,
                                                  .software = esp_app_get_description()->version, .programs = programs_list(), .update = &update,
                                                  .link = link.state, .link_text = link_text(link.state), .now = panel_time()});
    if (!text) return answer(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store"); // it has the device key
    const esp_err_t err = httpd_resp_sendstr(req, text);
    free(text);
    return req->content_len < sizeof(body) ? err : ESP_FAIL;
}

static esp_err_t on_settings(httpd_req_t *req)
{
    esp_err_t result = ESP_FAIL;
    if (!read_body(req) || !pin_is_right(req, &result)) return result;
    if (req->method == HTTP_GET) return send_state(req);
    // On trial nothing is saved. If the version before came back, the change would be gone, and with a new key all computers, too
    if (update_on_trial()) return explain(req, "409 Conflict", "The panel is trying a new version. Change this in a few minutes.");
    static change_t change;
    if (!read_change(body, &change)) return explain(req, "400 Bad Request", "The panel does not understand this page. Load it again.");
    const char *problem = NULL;
    if (change.what == NEW_KEY) settings_new_key();
    else if (change.what == NO_SERVER) settings_set_server(&(whereabouts_t){0});
    else if (change.what == ZONE) settings_set_zone(change.name, change.rule);
    else if (change.what == NIGHT) {
        const int light = night_after(settings.night, change.night).light;
        if (light != settings.night.light) light_show(light, 5); // hours alone show nothing
        settings_set_night(change.night);
    }
    else problem = accounts_change(&change);
    return problem ? explain(req, "409 Conflict", problem) : send_state(req);
}

// One task serves everybody, and the computers give up after 5 seconds. So it waits a second at most until all of a message
// is there (3 for a piece of an update, which is larger), and 3 seconds until the other side has taken an answer. The time
// between two of them counts against that.
typedef struct { int64_t waited, last, most; } wait_t;
static wait_t receiving[FD_SETSIZE], sending[FD_SETSIZE]; // of each connection
static volatile uint32_t answered; // when anybody got something from here, in milliseconds since the start

static int in_time(wait_t *w, int64_t start, int n)
{
    const int64_t now = milliseconds();
    w->waited = MAX(w->waited - (start - w->last), 0) + now - start;
    w->last = now;
    return n < 0 || w->waited > w->most ? HTTPD_SOCK_ERR_FAIL : n; // ends the connection
}

static int receive_some(httpd_handle_t unused, int s, char *to, size_t size, int flags)
{
    const int64_t start = milliseconds();
    return in_time(&receiving[s], start, recv(s, to, size, flags));
}

static int send_some(httpd_handle_t unused, int s, const char *from, size_t size, int flags)
{
    const int64_t start = milliseconds();
    const int n = send(s, from, size, flags);
    if (n > 0) answered = (uint32_t)milliseconds();
    return in_time(&sending[s], start, n);
}

static esp_err_t on_open(httpd_handle_t handle, int s)
{
    task = xTaskGetCurrentTaskHandle();
    receiving[s] = (wait_t){.most = 1000}, sending[s] = (wait_t){.most = 3000};
    httpd_sess_set_recv_override(handle, s, receive_some);
    httpd_sess_set_send_override(handle, s, send_some);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_usec = 500000}, sizeof(struct timeval)); // a single pause
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &(struct timeval){.tv_sec = 1}, sizeof(struct timeval));
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int)); // sends the end of an answer at once
    return ESP_OK;
}

// Reads all of a message: to this place, or away if there is none. A browser can lose an answer that comes before the end of it
static bool read_piece(httpd_req_t *req, uint8_t *to)
{
    for (size_t left = req->content_len; left;) {
        const int n = httpd_req_recv(req, to ? (char *)to : body, to ? left : MIN(left, sizeof(body)));
        if (n <= 0) return false;
        if (to) to += n;
        left -= (size_t)n;
    }
    return true;
}

// The page sends an update in pieces, so the computers can ask in between, and a broken connection costs only one of them
static esp_err_t on_update(httpd_req_t *req)
{
    unsigned at, of;
    if (req->content_len > UPDATE_PIECE || sscanf(req->uri, "/api/v1/update?at=%u&of=%u", &at, &of) != 2) return ESP_FAIL;
    esp_err_t unused;
    const char *problem = NULL;
    uint8_t *place = NULL;
    const bool allowed = pin_is_right(req, &unused); // if not, it has answered already
    if (allowed) {
        const int s = httpd_req_to_sockfd(req);
        place = update_place(at, of, req->content_len, &problem);
        receiving[s] = (wait_t){.most = 3000};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_sec = 2}, sizeof(struct timeval));
    }
    if (!read_piece(req, place) || !allowed) return ESP_FAIL;
    if (place) problem = update_add(req->content_len);
    if (problem) return explain(req, "409 Conflict", problem);
    char text[24];
    snprintf(text, sizeof(text), "{\"at\":%u}", (unsigned)update_wanted(of));
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, text);
}

static void start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 8192;
    config.max_req_hdr_len = 2048;    // a browser says a lot about itself
    config.lru_purge_enable = true;   // a connection that somebody left open gives way to a new one
    config.backlog_conn = 12;         // so many computers can ask at the same moment. The next one would wait a second
    config.open_fn = on_open;
    const httpd_uri_t pages[] = {
        {.uri = "/api/v1/proof", .method = HTTP_POST, .handler = on_proof},
        {.uri = "/api/v1/usage", .method = HTTP_POST, .handler = on_message}, {.uri = "/api/v1/computer", .method = HTTP_POST, .handler = on_message},
        {.uri = "/", .method = HTTP_GET, .handler = on_page}, {.uri = "/api/v1/settings", .method = HTTP_GET, .handler = on_settings},
        {.uri = "/api/v1/settings", .method = HTTP_POST, .handler = on_settings}, {.uri = "/api/v1/update", .method = HTTP_POST, .handler = on_update},
        {.uri = "/api/v1/server", .method = HTTP_POST, .handler = on_server},
    };
    esp_err_t err = httpd_start(&server, &config);
    for (size_t i = 0; err == ESP_OK && i < sizeof(pages) / sizeof(pages[0]); ++i) err = httpd_register_uri_handler(server, &pages[i]);
    ESP_LOGI(TAG, "Waiting for reports: %s", esp_err_to_name(err));
}

void server_keep(void)
{
    network_status_t net;
    network_get_status(&net);
    if (!net.online) return;
    if (!server) start();
    programs_start();
}

bool server_answers(void)
{
    static const char question[] = "GET /api/v1/settings HTTP/1.1\r\nHost: tokentanks\r\n\r\n", good[] = "HTTP/1.1 "; // without a PIN, it is a 401
    const struct sockaddr_in here = {.sin_family = AF_INET, .sin_port = htons(80), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    char text[sizeof(good)] = "";
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    const uint32_t start = (uint32_t)milliseconds();
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_sec = 5}, sizeof(struct timeval)); // as long as the computers wait
    if (!connect(s, (const struct sockaddr *)&here, sizeof(here)) && send(s, question, strlen(question), 0) > 0) recv(s, text, strlen(good), 0);
    closesocket(s);
    return !strcmp(text, good) || (int32_t)(answered - start) > 0; // or it is busy with slow ones, and meanwhile somebody got an answer
}

unsigned server_stack(void) { return task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0; }

const char *server_command(const char *line)
{
    if (strcmp(line, "server")) return NULL;
    printf("@%s, %u reports denied, %u malformed, %u bytes of its stack never used\n",
           !server ? "Not running" : panel_time() ? "Running" : "Waiting for the time", denied, malformed, server_stack());
    return "ok";
}
