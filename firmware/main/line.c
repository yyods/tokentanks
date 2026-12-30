#include "line.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "libssh/libssh.h"
#include "libssh/options.h"
#include "libssh/server.h" // only for ssh_set_message_callback(), which a client can use, too
#include "lwip/sockets.h"

// What the panel offers, and not everything that the library knows. None of it needs the chip's units for AES and ECDSA, which
// are off (BOARD.md, known fault 11). Servers after OpenSSH 10.7 will by default no longer take the first exchange of keys, but still
// the second one
static const struct { enum ssh_options_e what; const char *list; } offers[] = {
    {SSH_OPTIONS_KEY_EXCHANGE, "curve25519-sha256,ecdh-sha2-nistp384"},
    {SSH_OPTIONS_HOSTKEYS, "ssh-ed25519"},
    {SSH_OPTIONS_CIPHERS_C_S, "chacha20-poly1305@openssh.com,aes256-gcm@openssh.com"},
    {SSH_OPTIONS_CIPHERS_S_C, "chacha20-poly1305@openssh.com,aes256-gcm@openssh.com"},
    {SSH_OPTIONS_HMAC_C_S, "hmac-sha2-256-etm@openssh.com,hmac-sha2-256"},
    {SSH_OPTIONS_HMAC_S_C, "hmac-sha2-256-etm@openssh.com,hmac-sha2-256"},
};

enum { OPENS = 30000, WRITES = 15000 };     // milliseconds for all of it, also through a phone on the other side of the world

static ssh_session session;
static ssh_channel channel;
static char problem[100];

static int64_t milliseconds(void) { return esp_timer_get_time() / 1000; }

// Tries something again and again until the other side has answered. The library itself could wait without an end
#define UNTIL(end, again, call) ({ \
    int result; \
    while ((result = (call)) == (again) && milliseconds() < (end)) vTaskDelay(pdMS_TO_TICKS(20)); \
    result; })

bool line_init(void)
{
    char some[32];
    // It makes the names of a user's files, although it never needs one here. Without a home folder, it would not even begin
    setenv("HOME", "/nowhere", 1);
    return ssh_init() == SSH_OK && ssh_get_random(some, sizeof(some), 1); // 1: it takes new ones from the chip for this
}

static bool export(ssh_key key, bool secret, char *out, size_t size)
{
    char *text = NULL;
    const int err = secret ? ssh_pki_export_privkey_base64(key, NULL, NULL, NULL, &text) : ssh_pki_export_pubkey_base64(key, &text);
    const bool good = err == SSH_OK && strlen(text) < size;
    if (good) strcpy(out, text);
    ssh_string_free_char(text);
    return good;
}

bool line_new_secret(char out[SECRET])
{
    ssh_key key = NULL;
    char some[32];
    const bool good = ssh_get_random(some, sizeof(some), 1) && ssh_pki_generate_key(SSH_KEYTYPE_ED25519, NULL, &key) == SSH_OK
        && export(key, true, out, SECRET);
    ssh_key_free(key);
    return good;
}

bool line_public(const char *secret, char out[PUBLIC])
{
    ssh_key key = NULL;
    const bool good = ssh_pki_import_privkey_base64(secret, NULL, NULL, NULL, &key) == SSH_OK && export(key, false, out, PUBLIC);
    ssh_key_free(key);
    return good;
}

// A server can ask a client for something, too, such as a channel to it. 1: the answer is no. Otherwise such questions would pile up
static int deny(ssh_session s, ssh_message message, void *unused) { return 1; }

static opened_t meet(const char *server, int64_t end)
{
    if (UNTIL(end, SSH_AGAIN, ssh_connect(session)) != SSH_OK) return LINE_LOST;
    ssh_key key = NULL;
    char shown[PUBLIC];
    const bool known = ssh_get_server_publickey(session, &key) == SSH_OK && export(key, false, shown, sizeof(shown)) && !strcmp(shown, server);
    ssh_key_free(key);
    return known ? LINE_OPEN : LINE_OTHER;
}

static opened_t log_in(const char *secret, int64_t end)
{
    ssh_key key = NULL;
    int result = SSH_AUTH_ERROR;
    if (ssh_pki_import_privkey_base64(secret, NULL, NULL, NULL, &key) == SSH_OK)
        result = UNTIL(end, SSH_AUTH_AGAIN, ssh_userauth_publickey(session, NULL, key));
    ssh_key_free(key);
    return result == SSH_AUTH_SUCCESS ? LINE_OPEN : result == SSH_AUTH_DENIED || result == SSH_AUTH_PARTIAL ? LINE_DENIED : LINE_LOST;
}

static opened_t start(int64_t end)
{
    // The server starts the reporter whatever stands here, because the panel's key is allowed nothing else (reporter/link.go)
    return (channel = ssh_channel_new(session)) && UNTIL(end, SSH_AGAIN, ssh_channel_open_session(channel)) == SSH_OK
        && UNTIL(end, SSH_AGAIN, ssh_channel_request_exec(channel, "panel")) == SSH_OK ? LINE_OPEN : LINE_LOST;
}

opened_t line_open(int socket, const char *user, const char *server, const char *secret)
{
    const int64_t end = milliseconds() + OPENS;
    problem[0] = '\0';
    session = ssh_new();
    bool good = session && ssh_options_set(session, SSH_OPTIONS_PROCESS_CONFIG, &(bool){false}) == SSH_OK
        && ssh_options_set(session, SSH_OPTIONS_HOST, "server") == SSH_OK && ssh_options_set(session, SSH_OPTIONS_USER, user) == SSH_OK
        && ssh_options_set(session, SSH_OPTIONS_FD, &(socket_t){socket}) == SSH_OK;
    for (size_t i = 0; good && i < sizeof(offers) / sizeof(offers[0]); ++i) good = ssh_options_set(session, offers[i].what, offers[i].list) == SSH_OK;
    // ssh_connect() does this, too. But when it fails there, nobody closes the socket: the library does so only once it uses it
    if (!good || ssh_options_apply(session) != SSH_OK) { // no memory, or no name of a user
        closesocket(socket);
        line_close();
        return LINE_LOST;
    }
    ssh_set_blocking(session, 0);
    ssh_set_message_callback(session, deny, NULL);
    opened_t result = meet(server, end);
    if (result == LINE_OPEN) result = log_in(secret, end);
    if (result == LINE_OPEN) result = start(end);
    if (result != LINE_OPEN) line_close();
    return result;
}

int line_read(char *to, size_t size, int wait)
{
    char unwanted[64]; // what a shell there may complain about. Unread, it would fill the channel
    while (ssh_channel_read_nonblocking(channel, unwanted, sizeof(unwanted), 1) > 0) {}
    const int n = ssh_channel_read_timeout(channel, to, size, 0, wait);
    return n > 0 ? n : n == SSH_AGAIN && ssh_is_connected(session) ? 0 : -1;
}

bool line_write(const char *text, size_t size)
{
    for (const int64_t end = milliseconds() + WRITES; size;) {
        const int n = ssh_channel_write(channel, text, size);
        if (n < 0 || milliseconds() > end) return false;
        if (!n) vTaskDelay(pdMS_TO_TICKS(20));
        text += n, size -= (size_t)n;
    }
    return true;
}

void line_close(void)
{
    if (session && ssh_get_error_code(session) != SSH_NO_ERROR) {
        snprintf(problem, sizeof(problem), "%s", ssh_get_error(session));
        for (char *c = problem; *c; ++c) if (*c < ' ' || *c > '~') *c = '?'; // parts of it can come from the other side
    }
    ssh_free(session); // and the channel
    session = NULL, channel = NULL;
}

const char *line_problem(void) { return problem; }
