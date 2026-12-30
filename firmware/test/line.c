// The panel's side of the line to the owner's server (line.c) with the real library, as a program for this computer. It is no test by
// itself: tools\test_line.py starts it, and says what to do. The server is behind a port of this computer.
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#define vTaskDelay(ticks) Sleep(ticks)
#define setenv(name, value, overwrite) _putenv_s(name, value)
#include "../main/line.c"

int64_t esp_timer_get_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static int dial(const char *port)
{
    const struct sockaddr_in there = {.sin_family = AF_INET, .sin_port = htons((u_short)atoi(port)), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(s, (const struct sockaddr *)&there, sizeof(there))) exit(9);
    ioctlsocket(s, FIONBIO, &(u_long){1}); // as link.c does it
    return (int)s;
}

// Every piece of memory that the library takes and gives back (tools\test_line.py links it so)
static long pieces;
void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *old, size_t size);
void __real_free(void *old);
void *__wrap_malloc(size_t size) { return ++pieces, __real_malloc(size); }
void *__wrap_calloc(size_t n, size_t size) { return ++pieces, __real_calloc(n, size); }
void *__wrap_realloc(void *old, size_t size) { return pieces += !old, __real_realloc(old, size); }
void __wrap_free(void *old) { pieces -= old != NULL, __real_free(old); }
char *__wrap_strdup(const char *text) { return strcpy(__wrap_malloc(strlen(text) + 1), text); }

// "Couldn't apply options": on the chip, the library once gave up so before it had taken the socket
static bool cannot_begin;
int __real_ssh_options_apply(ssh_session s);
int __wrap_ssh_options_apply(ssh_session s) { return cannot_begin ? -1 : __real_ssh_options_apply(s); }

// The other side sends everything back. Many small pieces, and some that are larger than one packet of SSH
static bool echo(size_t total)
{
    static char out[70000], in[70000];
    for (size_t sent = 0, i = 0; sent < total; ++i) {
        const size_t size = 1 + (size_t)(rand() * 32768 + rand()) % (i % 5 ? 700 : sizeof(out));
        for (size_t k = 0; k < size; ++k) out[k] = (char)rand();
        if (!line_write(out, size)) return false;
        const int64_t end = milliseconds() + 20000;
        for (size_t got = 0; got < size;) {
            const int n = line_read(in + got, size - got, 100);
            if (n < 0 || milliseconds() > end) return false;
            got += (size_t)n;
        }
        if (memcmp(in, out, size)) return printf("not the same comes back\n"), false;
        sent += size;
    }
    return true;
}

// key FILE                                         makes a private key there, and prints the public one
// talk PORT USER SERVER FILE BYTES SECONDS COUNT   opens a line, sends so much back and forth, is silent for so long, sends it once more. So
//                                                  many times, whatever happens. Prints how it went, and what was not given back.
//                                                  A silence of -1 second: the library cannot begin
int main(int argc, char **argv)
{
    static const char *const words[] = {"open", "lost", "other", "denied"};
    static char secret[SECRET], public[PUBLIC], text[2000];
    WSADATA unused;
    setvbuf(stdout, NULL, _IONBF, 0);
    srand((unsigned)time(NULL));
    if (WSAStartup(MAKEWORD(2, 2), &unused) || !line_init() || argc < 3) return 9;
    FILE *const f = fopen(argv[argc == 3 ? 2 : 5], argc == 3 ? "wb" : "rb");
    if (!f) return 9;
    if (argc == 3) return !line_new_secret(secret) || !line_public(secret, public) || !fwrite(secret, strlen(secret), 1, f) || fclose(f) || puts(public) < 0;
    if (!fread(secret, 1, SECRET - 1, f) || fclose(f) || argc != 9) return 9;
    const int count = atoi(argv[8]);
    const int64_t start = milliseconds();
    long before = 0, sockets = 0;
    for (int i = 0; i < count; ++i) {
        const int s = dial(argv[2]);
        cannot_begin = atoi(argv[7]) < 0;
        const opened_t opened = line_open(s, argv[3], argv[4], secret);
        const char *how = words[opened];
        if (opened != LINE_OPEN && !closesocket((SOCKET)s)) printf("the socket is still open\n"), sockets++;
        if (opened == LINE_OPEN) {
            int n = 0;
            while (!strstr(text, "says\n") && (n = line_read(text + strlen(text), 20, 100)) >= 0) {}
            how = n >= 0 && echo((size_t)atoi(argv[6])) && line_read(text, 1, atoi(argv[7]) * 1000) == 0 && echo((size_t)atoi(argv[6])) ? "good" : "broken";
            line_close();
            memset(text, 0, sizeof(text));
        }
        if (i == count - 1) printf("%s, %d ms, %s\n", how, (int)(milliseconds() - start), line_problem());
        if (!i) before = pieces;
    }
    if (count > 1) printf("%ld pieces of memory lost\n", pieces - before);
    return sockets != 0;
}
