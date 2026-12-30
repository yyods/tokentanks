#include "server_screen.h"

#include <string.h>

#include "esp_timer.h"
#include "link.h"
#include "rules.h"
#include "ui.h"

enum { STAYS = 10 }; // seconds, once the panel is connected

static lv_obj_t *screen, *before, *title, *words, *note, *yes, *no, *close;
static lv_timer_t *timer;
static whereabouts_t server;
static int64_t agreed_at;   // in seconds since the start, or -1: the question is still open

static int64_t seconds(void) { return esp_timer_get_time() / 1000000; }

static void close_screen(void)
{
    lv_timer_delete(timer);
    lv_screen_load(before);
    lv_obj_delete_async(screen); // the button that was pressed is still in use
    screen = NULL;
}

static void on_close(lv_event_t *unused) { close_screen(); }

static void say(const char *text, const char *more)
{
    ui_set_text(words, text);
    ui_set_text(note, more);
    lv_obj_align_to(note, words, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 16);
}

static void refresh(lv_timer_t *unused)
{
    if (agreed_at < 0) {
        whereabouts_t waits;
        if (!link_offered(&waits)) close_screen(); // nobody has answered for ten minutes
        return;
    }
    link_status_t now;
    link_get_status(&now);
    if (now.state == LINK_OPEN && now.since >= agreed_at) {
        say("Connected.", "From now on, the panel gets numbers from this server wherever it is.");
        if (seconds() - now.since > STAYS) close_screen();
    } else {
        const bool known = now.state > LINK_OPEN;
        say(link_text(known ? now.state : LINK_CALLING), known ? "The panel goes on trying by itself." : "");
        if (lv_display_get_inactive_time(NULL) > 5 * MINUTE * 1000) close_screen();
    }
}

static void on_yes(lv_event_t *unused)
{
    link_decide(&server, true);
    agreed_at = seconds();
    ui_set_text(title, "The panel's server");
    ui_show(yes, false), ui_show(no, false), ui_show(close, true);
    refresh(NULL);
}

static void on_no(lv_event_t *unused)
{
    link_decide(&server, false);
    close_screen();
}

void server_screen_open(const whereabouts_t *there)
{
    if (screen) return;
    before = lv_screen_active();
    server = *there;
    agreed_at = -1;
    settings_t settings;
    settings_get(&settings);
    screen = ui_screen("server");
    title = ui_label(screen, 32, 25, "Shall the panel get numbers from this server?", &ui_font_28, UI_TEXT);
    close = ui_button(screen, 916, 12, 92, 64, LV_SYMBOL_CLOSE, UI_BUTTON, on_close);
    ui_show(close, false);
    char text[sizeof(server.user) + sizeof(server.host) + 64];
    lv_snprintf(text, sizeof(text), "%s@%s", server.user, server.host);
    lv_obj_set_width(ui_label(screen, 32, 108, text, &ui_font_36, UI_TEXT), 960); // the longest one takes four lines
    words = ui_label(screen, 32, 300, "", &ui_font_28, UI_TEXT);
    note = ui_label(screen, 32, 300, "", &ui_font_20, UI_SMALL);
    lv_obj_set_width(words, 960);
    lv_obj_set_width(note, 960);
    if (settings.server.host[0]) lv_snprintf(text, sizeof(text), "It takes the place of %s.", settings.server.host);
    else strcpy(text, "The panel then calls it from nearly any network.");
    say(text, "Say yes only if you have just given the command \"tokentanks-reporter server\" yourself.");
    yes = ui_button(screen, 32, 460, 200, 64, "Yes, use it", UI_BLUE, on_yes);
    no = ui_button(screen, 248, 460, 200, 64, "No", UI_BUTTON, on_no);
    ui_cover(screen);
    lv_screen_load(screen);
    timer = lv_timer_create(refresh, 200, NULL);
}
