#include "night_screen.h"

#include "light.h"
#include "rules.h"
#include "settings.h"
#include "ui.h"
#include "update.h"

enum { FROM, UNTIL, LIGHT, ROWS };
static lv_obj_t *screen, *before, *values[ROWS], *effect;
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
    settings_t settings;
    settings_get(&settings); // the settings page can change it too
    const night_t n = settings.night;
    char text[16];
    lv_snprintf(text, sizeof(text), "%02d:%02d", n.from / 2, n.from % 2 * 30);
    ui_set_text(values[FROM], text);
    lv_snprintf(text, sizeof(text), "%02d:%02d", n.until / 2, n.until % 2 * 30);
    ui_set_text(values[UNTIL], text);
    lv_snprintf(text, sizeof(text), "%d of %d", n.light, LIGHT_STEPS);
    ui_set_text(values[LIGHT], text);
    ui_set_text(effect, update_on_trial() ? "The panel is trying a new version. Change this in a few minutes."
                : n.from == n.until || n.light == LIGHT_STEPS ? "Like this, the panel never gets dim." : "At night, a touch makes it bright for a minute.");
}

static void on_press(lv_event_t *e)
{
    if (update_on_trial()) return; // if the version before comes back, the change would be gone. refresh() says it
    const int button = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e)), row = button / 2, by = button % 2 ? 1 : -1;
    settings_t settings;
    settings_get(&settings);
    night_t n = settings.night;
    if (row == LIGHT) n.light = LV_CLAMP(1, n.light + by, LIGHT_STEPS), light_show(n.light, 5);
    else if (row == FROM) n.from = (n.from + HALVES + by) % HALVES;
    else n.until = (n.until + HALVES + by) % HALVES;
    settings_set_night(n);
    refresh(NULL);
}

void night_screen_open(void)
{
    if (screen) return;
    before = lv_screen_active();
    screen = ui_screen("night");
    ui_label(screen, 32, 25, "Light at night", &ui_font_28, UI_TEXT);
    ui_button(screen, 916, 12, 92, 64, LV_SYMBOL_CLOSE, UI_BUTTON, on_close);
    for (int row = 0; row < ROWS; ++row) {
        const int y = 104 + row * 104;
        ui_text(screen, 32, y + 52, (const char *[]){"Dim from", "Until", "Light"}[row], &ui_font_28, UI_TEXT);
        lv_obj_set_user_data(ui_button(screen, 304, y, 96, 84, LV_SYMBOL_MINUS, UI_BUTTON, on_press), (void *)(intptr_t)(2 * row));
        lv_obj_set_user_data(ui_button(screen, 640, y, 96, 84, LV_SYMBOL_PLUS, UI_BUTTON, on_press), (void *)(intptr_t)(2 * row + 1));
        values[row] = ui_text(screen, 400, y + 57, "", &ui_font_42, UI_TEXT);
        lv_obj_set_width(values[row], 240);
        lv_obj_set_style_text_align(values[row], LV_TEXT_ALIGN_CENTER, 0);
    }
    ui_text(screen, 32, 452, "The panel shows each step of the light for 5 seconds.", &ui_font_26, UI_SOFT);
    effect = ui_text(screen, 32, 488, "", &ui_font_26, UI_SOFT);
    lv_display_trigger_activity(NULL); // the time starts now
    timer = lv_timer_create(refresh, 200, NULL);
    lv_screen_load(screen);
    refresh(NULL);
}
