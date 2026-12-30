#include "detail_screen.h"

#include <string.h>

#include "accounts.h"
#include "chart.h"
#include "details.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "home_screen.h"
#include "settings_screen.h"
#include "touch.h"
#include "ui.h"

static const char *TAG = "details";

enum { STRIP = 232, ROW = 150, ROW_X = 24, ROW_W = 184, BAR_Y = 118, BAR_H = 16 };
enum { LEFT = 264, RIGHT = 992 };

typedef struct {
    lv_obj_t *box, *name, *more, *number, *plus, *outline, *empty, *window, *level, *gap, *line;
    tank_t shown;
    bool chosen;
} row_t;

static lv_obj_t *screen, *before;
static lv_timer_t *timer;
static accounts_t all;
static row_t rows[PLACES];
static provider_t provider;     // of the account that is chosen. Its place can change when another one is added
static char code[17];

static void close_screen(void)
{
    lv_timer_delete(timer);
    lv_screen_load(before);
    lv_obj_delete_async(screen); // the button that was pressed is still in use
    screen = NULL;
}

static void on_close(lv_event_t *unused) { close_screen(); }

static void set_baseline(lv_obj_t *o, int baseline, const lv_font_t *font) { lv_obj_set_y(o, baseline - (font->line_height - font->base_line)); }

// ---- The strip ----

static void show_row(int i, const tank_t *t, bool chosen)
{
    row_t *const r = &rows[i];
    if (r->chosen == chosen && !memcmp(&r->shown, t, sizeof(*t))) return;
    r->shown = *t;
    r->chosen = chosen;
    const uint32_t background = chosen ? UI_CARD : UI_BACKGROUND;
    const bool tank = t->look != TANK_OUTLINE, line = tank && t->line >= 0;
    lv_obj_set_style_bg_color(r->box, lv_color_hex(background), 0);
    lv_obj_set_style_bg_color(r->gap, lv_color_hex(background), 0);
    ui_set_text(r->name, t->name);
    lv_obj_set_style_text_color(r->name, lv_color_hex(t->free ? UI_FREE : chosen ? UI_TEXT : UI_SMALL), 0);
    ui_set_text(r->more, t->free ? t->first : t->more);
    char number[16];
    lv_snprintf(number, sizeof(number), tank ? "%s%%" : "%s", t->reset ? "Reset" : t->number);
    const lv_font_t *const font = t->reset ? &ui_font_36 : &ui_font_48;
    lv_obj_set_style_text_font(r->number, font, 0);
    set_baseline(r->number, 104, font);
    ui_set_text(r->number, number);
    ui_show(r->number, !t->free);
    ui_show(r->plus, t->free);
    ui_show(r->outline, !tank);
    ui_show(r->empty, tank);
    ui_show(r->window, tank);
    ui_show(r->gap, line);
    ui_show(r->line, line);
    if (!tank) return;
    const int x = ROW_X + (LV_MAX(t->line, 0) * ROW_W + 5000) / 10000;
    lv_obj_set_style_bg_color(r->level, lv_color_hex(ui_tank_colors[t->look][0]), 0);
    lv_obj_set_style_bg_color(r->empty, lv_color_hex(ui_tank_colors[t->look][1]), 0);
    lv_obj_set_width(r->window, (t->level * ROW_W + 50) / 100);
    lv_obj_set_x(r->gap, x - 4);
    lv_obj_set_x(r->line, x - 2);
}

static void choose(const account_t *a);

// The account that is chosen already leads back, as the design has it
static void on_row(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= all.count) {
        close_screen(); // the settings lead back to the home screen
        settings_screen_open();
    } else if (rows[i].chosen) close_screen();
    else choose(&all.list[i]);
}

static void make_row(int i)
{
    row_t *const r = &rows[i];
    *r = (row_t){.box = ui_box(screen, 0, i * ROW, STRIP, ROW, UI_BACKGROUND)};
    lv_obj_add_flag(r->box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(r->box, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(r->box, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    r->name = ui_text(r->box, ROW_X, 32, "", &ui_font_26, UI_SMALL);
    r->more = ui_text(r->box, ROW_X, 56, "", &ui_font_20, UI_SMALL);
    lv_obj_set_size(r->name, STRIP - ROW_X - 8, ui_font_26.line_height); // one line. What is too long ends with dots
    lv_obj_set_size(r->more, STRIP - ROW_X - 8, ui_font_20.line_height);
    lv_label_set_long_mode(r->name, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_long_mode(r->more, LV_LABEL_LONG_MODE_DOTS);
    r->number = ui_text(r->box, ROW_X, 104, "", &ui_font_48, UI_TEXT);
    r->plus = ui_plus(r->box, ROW_X, 71, 32, 4);
    r->outline = ui_outline(r->box, ROW_X, BAR_Y, ROW_W, BAR_H, 5);
    r->empty = ui_box(r->box, ROW_X, BAR_Y, ROW_W, BAR_H, UI_BACKGROUND);
    lv_obj_set_style_radius(r->empty, 5, 0);
    r->window = ui_box(r->box, ROW_X, BAR_Y, 0, BAR_H, UI_BACKGROUND);
    lv_obj_set_style_bg_opa(r->window, LV_OPA_TRANSP, 0);
    r->level = ui_box(r->window, 0, 0, ROW_W, BAR_H, UI_BLUE);
    lv_obj_set_style_radius(r->level, 5, 0);
    r->gap = ui_box(r->box, 0, BAR_Y - 5, 8, BAR_H + 10, UI_BACKGROUND);
    r->line = ui_box(r->box, 0, BAR_Y - 5, 4, BAR_H + 10, UI_TEXT);
    lv_obj_set_style_radius(r->line, 2, 0);
}

// ---- The account ----

enum { TITLE = 46, HEADLINE = 98, EXPLANATION = 136, CHART_X = 320, CHART_Y = 166, DAYS = 364, DAY_NAME = 160 };

static lv_obj_t *title, *plan, *headline, *explanation;
static lv_obj_t *chart, *full, *none, *days[8], *labels[LABELS];
static const lv_font_t *const label_fonts[LABELS] = {[LABEL_BLANK] = &ui_font_20, [LABEL_END] = &ui_font_24m, [LABEL_TIME] = &ui_font_22};
static lv_obj_t *used, *names[MOST_PARTS], *bars[MOST_PARTS], *values[MOST_PARTS];
static lv_obj_t *facts[MOST_FACTS], *answers[MOST_FACTS];
static lv_obj_t *login, *again; // what is known about the login on the owner's server, and what to do about it
static details_t *shown, *next; // what is on the screen, and what should be there
static week_t *week;

// One line of text. What is too long ends with dots
static void put(lv_obj_t *label, int x, int width, int baseline, lv_text_align_t align, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_set_pos(label, x, baseline - (font->line_height - font->base_line));
    lv_obj_set_size(label, width, font->line_height);
    lv_obj_set_style_text_align(label, align, 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    ui_set_text(label, text);
}

static lv_obj_t *words(int x, int width, int baseline, lv_text_align_t align, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *const label = lv_label_create(screen);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    put(label, x, width, baseline, align, font, color, "");
    return label;
}

static int width_of(const char *text, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static void draw_cross(lv_event_t *e)
{
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(UI_TEXT);
    line.width = 4;
    line.round_start = line.round_end = 1;
    for (int i = 0; i < 2; ++i) {
        line.p1 = (lv_point_precise_t){a.x1 + 28, a.y1 + (i ? 48 : 28)};
        line.p2 = (lv_point_precise_t){a.x1 + 48, a.y1 + (i ? 28 : 48)};
        lv_draw_line(lv_event_get_layer(e), &line);
    }
}

static void show_chart(void)
{
    const details_t *const d = shown;
    static const uint32_t tints[] = {[TANK_BLUE] = 0x203850, [TANK_AMBER] = 0x484020, [TANK_RED] = 0x402428, [TANK_GRAY] = 0x303438};
    ui_show(chart, d->chart);
    ui_show(full, d->chart);
    ui_show(none, d->chart);
    for (int i = 0; i < 8; ++i) {
        ui_set_text(days[i], d->days[i].name);
        lv_obj_set_x(days[i], CHART_X + d->days[i].x - DAY_NAME / 2);
        lv_obj_set_style_text_color(days[i], lv_color_hex(d->days[i].today ? UI_TEXT : UI_SMALL), 0);
    }
    int widths[LABELS];
    spot_t places[LABELS];
    ui_set_text(labels[LABEL_BLANK], d->blank.text);
    ui_set_text(labels[LABEL_END], d->end_text);
    for (int i = 0; i < LABELS; ++i) widths[i] = width_of(lv_label_get_text(labels[i]), label_fonts[i]);
    place_labels(d, widths, places);
    for (int i = 0; i < LABELS; ++i) {
        ui_show(labels[i], places[i].y != NOWHERE);
        lv_obj_set_x(labels[i], CHART_X + places[i].x);
        set_baseline(labels[i], CHART_Y + places[i].y, label_fonts[i]);
    }
    if (d->chart) chart_draw(chart, d, places[LABEL_BLANK].y != NOWHERE, ui_tank_colors[d->tank.look][0], tints[d->tank.look]);
}

// Small bars: they lie for the computers, and stand for the days of the week. first, step and last: the baselines of the
// lines that both columns share
static void show_parts(int first, int step, int last)
{
    enum { THICK = 12, LONG = 72, HIGH = 80, BAR_X = 460, VALUE_X = 606, DAY_X = 281, DAY_W = 44 };
    const details_t *const d = shown;
    const int group = LV_MAX(d->together, 1), floor = last - 26; // the first bar is as wide as these days, and as high as their average
    int count = 0, most = 1000; // small numbers do not get long bars
    for (; count < MOST_PARTS && d->parts[count].name[0]; ++count) most = LV_MAX(most, d->parts[count].percent * 100 / (count ? 1 : group));
    put(used, LEFT, 342, first, LV_TEXT_ALIGN_LEFT, &ui_font_22, UI_SMALL, d->used);
    for (int i = 0; i < MOST_PARTS; ++i) {
        const int percent = d->parts[i].percent;
        const bool on = i < count, has_value = on && percent >= 0 && (!i || i >= group);
        ui_show(names[i], on);
        ui_show(values[i], has_value);
        ui_show(bars[i], has_value && percent);
        if (!on) continue;
        const int length = LV_MAX(percent * 100 / (i ? 1 : group) * (d->by_day ? HIGH : LONG) / most, 4);
        char text[8];
        lv_snprintf(text, sizeof(text), d->by_day ? "%d" : "%d%%", percent);
        lv_obj_set_style_bg_color(bars[i], lv_color_hex(d->parts[i].unknown ? UI_PRESSED : UI_PART), 0);
        if (d->by_day) {
            const int x = DAY_X + i * DAY_W, more = i ? 0 : (group - 1) * DAY_W, top = percent ? floor - length : floor;
            put(names[i], x - DAY_W / 2, DAY_W, last, LV_TEXT_ALIGN_CENTER, &ui_font_22, d->parts[i].today ? UI_TEXT : UI_SMALL, d->parts[i].name);
            put(values[i], x - DAY_W / 2, DAY_W + more, top - 7, LV_TEXT_ALIGN_CENTER, &ui_font_22, UI_TEXT, text);
            lv_obj_set_pos(bars[i], x - THICK / 2, top);
            lv_obj_set_size(bars[i], THICK + more, length);
        } else {
            const int baseline = first + (i + 1) * step;
            put(names[i], LEFT, BAR_X - 6 - LEFT, baseline, LV_TEXT_ALIGN_LEFT, &ui_font_24, UI_TEXT, d->parts[i].name);
            put(values[i], VALUE_X - 70, 70, baseline, LV_TEXT_ALIGN_RIGHT, &ui_font_24, UI_TEXT, text);
            lv_obj_set_pos(bars[i], BAR_X, baseline - 14);
            lv_obj_set_size(bars[i], length, THICK);
        }
    }
}

static void show_lists(void)
{
    const details_t *const d = shown;
    int rows = 0, count = 0;
    while (!d->by_day && rows < MOST_PARTS && d->parts[rows].name[0]) ++rows;
    while (count < MOST_FACTS && d->facts[count].name[0]) ++count;
    const bool six = LV_MAX(rows + 1, count) > 5;
    const int first = six ? 408 : 411, step = six ? 32 : 36;
    show_parts(first, step, first + (six ? 5 : 4) * step);
    ui_show(login, d->login[0]);
    ui_show(again, d->login[0]);
    ui_set_text(login, d->login);
    set_baseline(login, first + step, &ui_font_24);
    set_baseline(again, first + 2 * step, &ui_font_24);
    for (int i = 0; i < MOST_FACTS; ++i) {
        ui_set_text(facts[i], d->facts[i].name);
        ui_set_text(answers[i], d->facts[i].value);
        set_baseline(facts[i], first + i * step, &ui_font_24);
        set_baseline(answers[i], first + i * step, &ui_font_24);
    }
}

static void refresh(lv_timer_t *unused)
{
    if (lv_screen_active() != screen) return; // another one is above this one
    accounts_get(&all);
    const account_t *const a = find_account(&all, provider, code);
    if (!on_panel(&all, a) || lv_display_get_inactive_time(NULL) > MINUTE * 1000) {
        close_screen();
        return;
    }
    const int64_t now = panel_time();
    const bar_t *bar;
    const bool no_network = home_screen_offline(&bar);
    for (int i = 0; i < PLACES; ++i) {
        const tank_t t = tank_of(i < all.count ? &all.list[i] : NULL, now, no_network, 0); // a row has no room for the texts
        show_row(i, &t, &all.list[i] == a);
    }
    accounts_week(a, week);
    details_of(next, a, week, now, bar, no_network, accounts_until(a));
    if (!memcmp(shown, next, sizeof(*shown))) return;
    *shown = *next;
    ui_set_text(title, shown->title);
    ui_set_text(plan, shown->plan);
    const int width = LV_MIN(width_of(shown->title, &ui_font_28m) + 1, 892 - LEFT - 14 - LV_MIN(width_of(shown->plan, &ui_font_24), 200));
    lv_obj_set_width(title, width);
    lv_obj_set_x(plan, LEFT + width + 14);
    lv_obj_set_width(plan, 892 - LEFT - 14 - width);
    ui_set_text(headline, shown->headline);
    ui_set_text(explanation, shown->explanation);
    show_chart();
    show_lists();
}

// The PRD allows 200 ms from the tap to here (section 9). Until it is on the glass, up to one more picture passes, 17 ms.
static void on_drawn(lv_event_t *e)
{
    touch_status_t touch;
    touch_get_status(&touch);
    ESP_LOGI(TAG, "Drawn %d ms after the finger was lifted", (int)((esp_timer_get_time() - touch.lifted) / 1000));
    lv_display_remove_event_cb_with_user_data(lv_event_get_target(e), on_drawn, NULL);
}

static void choose(const account_t *a)
{
    provider = a->last.provider;
    strcpy(code, a->last.code);
    refresh(NULL);
    if (!screen) return; // the account has just gone
    ui_cover(screen); // the second tap of a double tap would lead back
    lv_display_add_event_cb(lv_display_get_default(), on_drawn, LV_EVENT_REFR_READY, NULL);
}

void detail_screen_open(const account_t *a)
{
    if (screen) return;
    if (!week) { // they stay for the next time
        week = heap_caps_malloc(sizeof(*week), MALLOC_CAP_SPIRAM);
        shown = heap_caps_malloc(sizeof(*shown), MALLOC_CAP_SPIRAM);
        next = heap_caps_malloc(sizeof(*next), MALLOC_CAP_SPIRAM);
        assert(week && shown && next);
    }
    memset(shown, 0, sizeof(*shown));
    before = lv_screen_active();
    screen = ui_screen("details");
    for (int i = 0; i < PLACES; ++i) make_row(i);
    ui_box(screen, STRIP, 0, 1024 - STRIP, 600, UI_CARD);

    title = words(LEFT, 600, TITLE, LV_TEXT_ALIGN_LEFT, &ui_font_28m, UI_TEXT);
    plan = words(LEFT, 600, TITLE, LV_TEXT_ALIGN_LEFT, &ui_font_24, UI_SMALL);
    headline = words(LEFT, 636, HEADLINE, LV_TEXT_ALIGN_LEFT, &ui_font_42, UI_TEXT);
    explanation = words(LEFT, RIGHT - LEFT, EXPLANATION, LV_TEXT_ALIGN_LEFT, &ui_font_26, UI_SOFT);
    lv_obj_t *const close = ui_button(screen, 916, 18, 76, 76, "", UI_BUTTON, on_close);
    lv_obj_set_style_radius(close, 12, 0);
    lv_obj_add_event_cb(close, draw_cross, LV_EVENT_DRAW_MAIN_END, NULL);

    chart = chart_create(screen, CHART_X, CHART_Y);
    full = words(CHART_X - 68, 60, CHART_Y + 6, LV_TEXT_ALIGN_RIGHT, &ui_font_20, UI_SMALL);
    lv_label_set_text(full, "100%");
    none = words(CHART_X - 68, 60, CHART_Y + CHART_H + 6, LV_TEXT_ALIGN_RIGHT, &ui_font_20, UI_SMALL);
    lv_label_set_text(none, "0%");
    for (int i = 0; i < 8; ++i) days[i] = words(CHART_X, DAY_NAME, DAYS, LV_TEXT_ALIGN_CENTER, &ui_font_22, UI_SMALL);
    static const uint32_t colors[LABELS] = {[LABEL_BLANK] = UI_SMALL, [LABEL_END] = UI_TEXT, [LABEL_TIME] = UI_SOFT};
    for (int i = 0; i < LABELS; ++i) labels[i] = ui_text(screen, 0, 0, i == LABEL_TIME ? "time left" : "", label_fonts[i], colors[i]);
    lv_obj_set_style_text_line_space(labels[LABEL_BLANK], 25 - ui_font_20.line_height, 0);

    used = words(LEFT, 342, 0, LV_TEXT_ALIGN_LEFT, &ui_font_22, UI_SMALL);
    for (int i = 0; i < MOST_PARTS; ++i) {
        names[i] = words(LEFT, 190, 0, LV_TEXT_ALIGN_LEFT, &ui_font_24, UI_TEXT);
        bars[i] = ui_box(screen, 460, 0, 0, 12, UI_PART);
        lv_obj_set_style_radius(bars[i], 4, 0);
        values[i] = words(536, 70, 0, LV_TEXT_ALIGN_RIGHT, &ui_font_24, UI_TEXT);
    }
    login = words(LEFT, 342, 0, LV_TEXT_ALIGN_LEFT, &ui_font_24, UI_TEXT);
    again = words(LEFT, 342, 0, LV_TEXT_ALIGN_LEFT, &ui_font_24, UI_SMALL);
    lv_label_set_text(again, "Sign in there again.");
    for (int i = 0; i < MOST_FACTS; ++i) {
        facts[i] = words(650, 170, 0, LV_TEXT_ALIGN_LEFT, &ui_font_24, UI_SMALL);
        answers[i] = words(792, 200, 0, LV_TEXT_ALIGN_RIGHT, &ui_font_24, UI_TEXT);
    }
    lv_display_trigger_activity(NULL); // the minute starts now
    timer = lv_timer_create(refresh, 200, NULL);
    lv_screen_load(screen);
    choose(a);
}
