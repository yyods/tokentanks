#pragma once

// Facts about the panel, for a person or a test. The diagnostics screen shows them (PRD M-6).

typedef struct { const char *name; char value[132]; } fact_t;
enum { ALL_FACTS = 20 };
int status_facts(fact_t f[ALL_FACTS]); // the more useful ones first. Returns how many

void status_start(void); // counts this start, and finds out how the last one ended
const char *status_last_start(void); // that is how
void status_keep(void);  // once a second. For a long test, it writes the free memory into the log every minute

// Debug commands: status, memory (since the last time), hog (use up all memory for DMA), stress on|off (write to flash and
// redraw all the time), crash
const char *status_command(const char *line);
