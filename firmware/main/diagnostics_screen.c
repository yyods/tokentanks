#include "diagnostics_screen.h"

#include "rules.h"
#include "status.h"
#include "ui.h"

static lv_obj_t *screen, *before, *names[ALL_FACTS], *values[ALL_FACTS];
static lv_timer_t *timer;

static void close_screen(void)
{
    lv_timer_delete(timer);
    lv_screen_load(before);
    lv_obj_delete_async(screen); // the button that was pressed is still in use
    screen = NULL;
}

static void on_close(lv_event_t *unused) { close_screen(); }

static void refresh(lv_timer_t *unused)
{
    if (lv_display_get_inactive_time(NULL) > 5 * MINUTE * 1000) return close_screen();
    static fact_t facts[ALL_FACTS];
    const int n = status_facts(facts);
    for (int i = 0; i < ALL_FACTS; ++i) {
        ui_set_text(names[i], i < n ? facts[i].name : "");
        ui_set_text(values[i], i < n ? facts[i].value : "");
    }
}

void diagnostics_screen_open(void)
{
    if (screen) return;
    before = lv_screen_active();
    screen = ui_screen("diagnostics");
    ui_label(screen, 32, 25, "Diagnostics", &ui_font_28, UI_TEXT);
    ui_button(screen, 916, 12, 92, 64, LV_SYMBOL_CLOSE, UI_BUTTON, on_close);
    for (int i = 0; i < ALL_FACTS; ++i) {
        const int y = 80 + i * 26;
        names[i] = ui_label(screen, 32, y, "", &ui_font_20, UI_SMALL);
        values[i] = ui_label(screen, 160, y, "", &ui_font_20, UI_TEXT);
        lv_obj_set_size(values[i], 840, ui_font_20.line_height); // of one line. What is too long ends with dots
        lv_label_set_long_mode(values[i], LV_LABEL_LONG_MODE_DOTS);
    }
    lv_display_trigger_activity(NULL); // the time starts now
    timer = lv_timer_create(refresh, 1000, NULL);
    lv_screen_load(screen);
    refresh(NULL);
}
