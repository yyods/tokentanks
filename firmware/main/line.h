#pragma once
#include <stdbool.h>
#include <stddef.h>

// One connection over SSH to the owner's server (PRD 7.10), with the library libssh. One task uses it (link.c). No part of
// the board is needed here, so tools\test_line.py tests it on a computer, with a real OpenSSH on the other side.

enum { SECRET = 480, PUBLIC = 69 };         // room for the text of a private key, and of a public one

// These use random numbers. So their caller has to switch on the chip's source of strong ones (settings.h) meanwhile
bool line_init(void);                       // once. False: there was no memory for it
bool line_new_secret(char out[SECRET]);     // a private key for this panel

bool line_public(const char *secret, char out[PUBLIC]); // the public key to it, as it stands in ~/.ssh/authorized_keys

typedef enum {
    LINE_OPEN,                              // the reporter runs on the other side
    LINE_LOST,                              // nobody answers, or it is no SSH server, or it has given up
    LINE_OTHER,                             // another server, or the same one with a new key. It has not heard who the panel is
    LINE_DENIED,                            // the server does not let the panel in
} opened_t;

// Takes over a socket that is connected already, and closes it whatever happens. server: its public key
opened_t line_open(int socket, const char *user, const char *server, const char *secret);
int line_read(char *to, size_t size, int milliseconds); // so many bytes, or 0 if nothing has come in that time. -1: it has ended
bool line_write(const char *text, size_t size);
void line_close(void);
const char *line_problem(void);             // why it was lost, for the log: the library's words
