#pragma once
#include <stdbool.h>

// Takes reports at POST /api/v1/usage (PRD 7.3) and what computers say of themselves at POST /api/v1/computer (7.6), and has the
// settings page (6.4), which asks for everything at /api/v1/settings. It starts as soon as the panel has a network. Until
// then computers cannot connect, and until the panel has the time, their reports get 503. Their reporters try again.
void server_init(void); // before everything else here
void server_keep(void); // once a second
bool server_answers(void); // does it, right now? Waits for up to 5 seconds, so its own task must not ask
unsigned server_stack(void); // so many bytes of its task's stack were never used

// What a computer says: a report, or that it is there. The answer is a status of HTTP. Any task can call this, and link.c does
// it with what the owner's server says.
int server_take(bool report, const char *message, bool from_server);

// Debug command: server (is it running?)
const char *server_command(const char *line);
