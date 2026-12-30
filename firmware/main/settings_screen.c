#include "settings_screen.h"

#include <string.h>

#include "diagnostics_screen.h"
#include "network.h"
#include "night_screen.h"
#include "rules.h"
#include "settings.h"
#include "ui.h"
#include "wifi_screen.h"

static lv_obj_t *screen, *before, *page, *code, *name, *address, *pin, *offline;
static lv_timer_t *timer;
static char shown[64]; // what the code says

static void close_screen(void)
{
    lv_timer_delete(timer);
    lv_screen_load(before);
    lv_obj_delete_async(screen); // the button that was pressed is still in use
    screen = NULL;
}

static void on_close(lv_event_t *unused) { close_screen(); }

static void on_wifi(lv_event_t *unused) { wifi_screen_open(); }

static void on_diagnostics(lv_event_t *unused) { diagnostics_screen_open(); }

static void on_night(lv_event_t *unused) { night_screen_open(); }

static void refresh(lv_timer_t *unused)
{
    if (lv_screen_active() != screen) return; // another one is above this one
    if (lv_display_get_inactive_time(NULL) > 5 * MINUTE * 1000) return close_screen(); // typing the address takes its time
    network_status_t net;
    settings_t settings;
    network_get_status(&net);
    settings_get(&settings);
    ui_show(page, net.online);
    ui_show(offline, !net.online);
    ui_set_text(offline, net.text);
    if (!net.online) return;
    char text[80];
    lv_snprintf(text, sizeof(text), "http://%s/#%s", net.address, settings.pin); // the page takes the PIN from there
    if (strcmp(text, shown)) strcpy(shown, text), lv_qrcode_update(code, text, strlen(text));
    lv_snprintf(text, sizeof(text), "http://%s.local", net.name);
    ui_set_text(name, text);
    lv_snprintf(text, sizeof(text), "or http://%s", net.address);
    ui_set_text(address, text);
    lv_snprintf(text, sizeof(text), "%.3s %s", settings.pin, settings.pin + 3);
    ui_set_text(pin, text);
}

bool settings_screen_is_open(void) { return screen && lv_screen_active() == screen; }

void settings_screen_open(void)
{
    if (screen) return;
    before = lv_screen_active();
    shown[0] = '\0';
    screen = ui_screen("settings");
    ui_label(screen, 32, 25, "Settings", &ui_font_28, UI_TEXT);
    ui_button(screen, 916, 12, 92, 64, LV_SYMBOL_CLOSE, UI_BUTTON, on_close);

    page = ui_box(screen, 0, 92, 1024, 400, UI_BACKGROUND);
    lv_obj_t *const paper = ui_box(page, 32, 24, 336, 336, 0xFFFFFF); // a code needs a white frame, 4 of its squares wide
    lv_obj_set_style_radius(paper, 8, 0);
    code = lv_qrcode_create(paper);
    lv_qrcode_set_size(code, 264);
    lv_obj_set_user_data(code, shown); // for the debug command "look"
    lv_obj_center(code);
    ui_text(page, 416, 46, "Computers, accounts, time zone, updates:", &ui_font_28m, UI_TEXT);
    ui_text(page, 416, 98, "Scan the code with a phone,", &ui_font_26, UI_SOFT);
    ui_text(page, 416, 134, "or open this in the browser of any computer:", &ui_font_26, UI_SOFT);
    name = ui_text(page, 416, 204, "", &ui_font_36, UI_TEXT);
    address = ui_text(page, 416, 248, "", &ui_font_28, UI_SMALL);
    ui_text(page, 416, 346, "PIN", &ui_font_28, UI_SMALL);
    pin = ui_text(page, 486, 346, "", &ui_font_42, UI_TEXT);
    offline = ui_label(screen, 32, 250, "", &ui_font_28, UI_TEXT);

    // What they open has no button at the same place, so a double tap opens or closes nothing else
    ui_button(screen, 16, 508, 320, 76, "Light at night", UI_BUTTON, on_night);
    ui_button(screen, 352, 508, 320, 76, "Diagnostics", UI_BUTTON, on_diagnostics);
    ui_button(screen, 688, 508, 320, 76, "Choose Wi-Fi", UI_BUTTON, on_wifi);
    ui_cover(screen); // a tap on a free place leads here, perhaps a double tap
    lv_display_trigger_activity(NULL); // the time starts now
    timer = lv_timer_create(refresh, 200, NULL);
    lv_screen_load(screen);
    refresh(NULL);
}
