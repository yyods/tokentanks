#include "home_screen.h"

#include <string.h>

#include "accounts.h"
#include "detail_screen.h"
#include "esp_timer.h"
#include "link.h"
#include "network.h"
#include "server_screen.h"
#include "settings.h"
#include "settings_screen.h"
#include "ui.h"
#include "update.h"
#include "wifi_screen.h"

enum { COLUMN = 256, TANK_X = 40, TANK_Y = 219, TANK_W = 176, TANK_H = 289, RADIUS = 10 };
enum { BAR = 36, NAME = 80, MORE = 111, NUMBER = 201, FIRST = 544, SECOND = 582 }; // baselines of the texts
enum { BAR_LEFT = TANK_X, BAR_RIGHT = 1024 - TANK_X, SIGNAL_W = 40, SIGNAL_H = 28 };

typedef struct {
    lv_obj_t *name, *more, *number, *percent, *left, *first, *second;
    lv_obj_t *outline, *mark, *plus; // of a tank without numbers
    lv_obj_t *empty, *window, *level; // the window shows only the lower part of a full tank
    lv_obj_t *gap, *line;
    tank_t shown;
} column_t;

static lv_obj_t *screen, *picture, *tanks, *waiting, *address; // the picture holds all the others, so that it can move
static lv_obj_t *clock_text, *date_text, *news_text, *signal_box;
static bar_t bar;           // what it says
static bool no_network;     // for so long that all tanks are gray
static int arcs;            // of the Wi-Fi symbol, 0: no network
static bool crossed_out;
static column_t columns[PLACES];
static accounts_t all;

static lv_obj_t *text(lv_obj_t *parent, int x, int width, int baseline, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *o = ui_text(parent, x, baseline, "", font, color);
    if (width) lv_obj_set_width(o, width);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_CLIP);
    return o;
}

// A Wi-Fi symbol like on a phone: a dot and two arcs, dim where the signal is too weak.
static void draw_signal(lv_event_t *e)
{
    lv_layer_t *const layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center.x = a.x1 + SIGNAL_W / 2;
    arc.center.y = a.y2 + 1;
    arc.start_angle = 225;
    arc.end_angle = 315;
    for (int i = 0; i < 3; ++i) {
        arc.radius = 8 + i * 10;
        arc.width = i ? 5 : 8;
        arc.color = lv_color_hex(i < arcs ? UI_SMALL : UI_PRESSED);
        lv_draw_arc(layer, &arc);
    }
    if (!crossed_out) return;
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.round_start = line.round_end = 1;
    line.p1 = (lv_point_precise_t){a.x1 + 8, a.y1 + 2};
    line.p2 = (lv_point_precise_t){a.x1 + 32, a.y1 + 26};
    for (int gap = 1; gap >= 0; --gap) { // first a wider line in the color of the background
        line.width = gap ? 10 : 4;
        line.color = lv_color_hex(gap ? UI_BACKGROUND : UI_TEXT);
        lv_draw_line(layer, &line);
    }
}

static void show_bar(const accounts_t *all, const network_status_t *net, int64_t running, int64_t online)
{
    const char *const fault = net->off ? "Wi-Fi fault: switch off and on" : net->ready && !net->ssid[0] ? "No Wi-Fi chosen" : NULL;
    link_status_t server;
    link_get_status(&server);
    const int64_t no_server = server.state == LINK_NONE || server.state == LINK_OPEN ? 0 : running - server.since;
    bar = bar_of(all, panel_time(), running, online, no_server, fault);
    if (server.state == LINK_OPEN && running - server.since < 2 * MINUTE) bar.cut_off = true; // its reporter is just reading the numbers
    const char *const news = update_news(bar.trouble);
    if (news) strlcpy(bar.news, news, sizeof(bar.news)), bar.trouble = false;
    const bar_t b = bar;
    if (strcmp(lv_label_get_text(clock_text), b.time)) {
        lv_label_set_text(clock_text, b.time);
        lv_obj_set_style_text_color(clock_text, lv_color_hex(b.date[0] ? UI_TEXT : UI_SMALL), 0);
    }
    ui_set_text(date_text, b.date);
    static bool trouble;
    if (trouble != b.trouble) {
        trouble = b.trouble;
        const lv_font_t *const font = trouble ? &ui_font_36 : &ui_font_28;
        lv_obj_set_style_text_font(news_text, font, 0);
        lv_obj_set_style_text_color(news_text, lv_color_hex(trouble ? UI_TEXT : UI_SMALL), 0);
        lv_obj_set_y(news_text, BAR - (font->line_height - font->base_line));
    }
    ui_set_text(news_text, b.news);

    // Near a limit, the symbol stays as it is. Otherwise it would flicker.
    const int least = network_signal_level(net->signal - 2), most = network_signal_level(LV_MIN(net->signal + 2, -1));
    const int now = !net->online ? 0 : !net->signal ? LV_MAX(arcs, 1) : LV_CLAMP(least, arcs, most);
    if (now != arcs || b.no_wifi != crossed_out) arcs = now, crossed_out = b.no_wifi, lv_obj_invalidate(signal_box);
}

static void show_tank(int i, tank_t t)
{
    column_t *const c = &columns[i];
    const int line = t.line < 0 ? -1 : (t.line * TANK_H + 5000) / 10000; // it moves by a pixel every half hour
    t.line = line;
    if (!memcmp(&c->shown, &t, sizeof(t))) return;
    c->shown = t;
    const int x = i * COLUMN;
    const bool tank = t.look != TANK_OUTLINE;

    ui_set_text(c->name, t.name);
    lv_obj_set_style_text_color(c->name, lv_color_hex(t.free ? UI_FREE : UI_TEXT), 0);
    lv_label_set_text(c->more, t.more);
    lv_label_set_text(c->number, t.number);
    ui_show(c->percent, tank);
    ui_show(c->left, tank);
    lv_obj_update_layout(c->number);
    const int number = lv_obj_get_width(c->number), beside = tank ? 8 + LV_MAX(lv_obj_get_width(c->percent), lv_obj_get_width(c->left)) : 0;
    const int start = x + (COLUMN - number - beside) / 2;
    lv_obj_set_x(c->number, start);
    lv_obj_set_x(c->percent, start + number + 8);
    lv_obj_set_x(c->left, start + number + 8);

    ui_show(c->outline, !tank);
    ui_show(c->plus, t.free);
    ui_show(c->mark, t.reset);
    ui_show(c->empty, tank);
    ui_show(c->window, tank);
    ui_show(c->gap, tank && line >= 0);
    ui_show(c->line, tank && line >= 0);
    if (tank) {
        const int level = (t.level * TANK_H + 50) / 100;
        lv_obj_set_style_bg_color(c->level, lv_color_hex(ui_tank_colors[t.look][0]), 0);
        lv_obj_set_style_bg_color(c->empty, lv_color_hex(ui_tank_colors[t.look][1]), 0);
        lv_obj_set_pos(c->window, x + TANK_X, TANK_Y + TANK_H - level);
        lv_obj_set_height(c->window, level);
        lv_obj_set_y(c->level, level - TANK_H);
        lv_obj_set_y(c->gap, TANK_Y + TANK_H - line - 5);
        lv_obj_set_y(c->line, TANK_Y + TANK_H - line - 3);
    }

    lv_label_set_text(c->first, t.first);
    lv_label_set_text(c->second, t.second);
    const lv_font_t *const font = t.small ? &ui_font_28 : &ui_font_36;
    lv_obj_set_style_text_font(c->second, font, 0);
    lv_obj_set_y(c->second, SECOND - (font->line_height - font->base_line));
}

static void refresh(lv_timer_t *unused)
{
    static int64_t changed_at; // when the network came or went, in seconds since the start
    static bool online, offered;
    network_status_t net;
    network_get_status(&net);
    const shift_t shift = shift_of(panel_time());
    lv_obj_set_pos(picture, shift.x, shift.y); // LVGL does nothing if it stands there already
    const int64_t now = esp_timer_get_time() / 1000000;
    if (net.online != online) online = net.online, changed_at = now;
    const int64_t since = now - changed_at;
    if (net.ready && !net.ssid[0] && !offered && lv_screen_active() == screen) offered = true, wifi_screen_open(); // once, so that it can be closed

    whereabouts_t there;
    if (link_offered(&there) && (lv_screen_active() == screen || settings_screen_is_open())) server_screen_open(&there);

    accounts_get(&all);
    show_bar(&all, &net, now, online ? since : -LV_MAX(since, 1));
    no_network = !online && since >= LONG_OFFLINE;
    for (int i = 0; i < PLACES; ++i) {
        const account_t *const a = i < all.count ? &all.list[i] : NULL;
        show_tank(i, tank_of(a, panel_time(), no_network, a ? accounts_until(a) : 0));
    }

    const bool nothing = !all.count;
    if (nothing == lv_obj_has_flag(waiting, LV_OBJ_FLAG_HIDDEN)) ui_show(tanks, !nothing), ui_show(waiting, nothing), ui_show(address, nothing);
    if (!nothing) return;
    char where[96];
    settings_t settings;
    settings_get(&settings);
    if (net.online) lv_snprintf(where, sizeof(where), "Open http://%s in its browser. The PIN is %s.", net.address, settings.pin);
    else strlcpy(where, net.text, sizeof(where));
    ui_set_text(address, where);
}

bool home_screen_is_open(void) { return lv_screen_active() == screen; }

bool home_screen_offline(const bar_t **says)
{
    *says = &bar;
    return no_network;
}

static uint32_t shown_at, landed_at; // the screen, and the finger. If that moves, it counts from there on
static lv_point_t place;
static bool moved;

static void on_shown(lv_event_t *unused) { shown_at = lv_tick_get(); }

static void on_touch(lv_event_t *e)
{
    const bool lands = lv_event_get_code(e) == LV_EVENT_PRESSED;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (lands || LV_ABS(p.x - place.x) > 40 || LV_ABS(p.y - place.y) > 40) landed_at = lv_tick_get(), place = p, moved = !lands;
    if (lv_tick_elaps(landed_at) < 3000) return;
    lv_indev_wait_release(lv_indev_active()); // the finger that is still there must not press anything on the next screen
    settings_screen_open();
}

// A tap anywhere in a column: the details of its account. A free place leads to the settings, whose page says how to add one.
// Before the first report, all of the screen is free.
static void on_lift(lv_event_t *unused)
{
    if (moved || lv_tick_elaps(landed_at) > 1000) return; // a swipe, or a finger that gave up on the settings
    if (landed_at - shown_at < 400) return;               // the second tap on a × that has just gone
    const int i = LV_CLAMP(0, place.x / COLUMN, PLACES - 1);
    if (i < all.count) detail_screen_open(&all.list[i]);
    else settings_screen_open();
}

void home_screen_show(void)
{
    screen = ui_screen("home");
    lv_obj_add_event_cb(screen, on_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(screen, on_touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(screen, on_lift, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(screen, on_shown, LV_EVENT_SCREEN_LOADED, NULL);
    picture = ui_box(screen, 0, 0, 1024, 600, UI_BACKGROUND);
    tanks = ui_box(picture, 0, 0, 1024, 600, UI_BACKGROUND);
    waiting = text(picture, 0, 1024, 290, &ui_font_36, UI_TEXT);
    lv_label_set_text(waiting, "Now set up the first computer");
    address = text(picture, 0, 1024, 340, &ui_font_28, UI_SMALL);
    ui_show(tanks, false);

    clock_text = text(picture, BAR_LEFT, 0, BAR, &ui_font_36, UI_TEXT);
    lv_obj_set_style_text_letter_space(clock_text, 1, 0);
    date_text = text(picture, BAR_LEFT + 134, 0, BAR, &ui_font_36, UI_SMALL);
    signal_box = ui_box(picture, BAR_RIGHT - SIGNAL_W, BAR + 2 - SIGNAL_H, SIGNAL_W, SIGNAL_H, UI_BACKGROUND);
    lv_obj_add_event_cb(signal_box, draw_signal, LV_EVENT_DRAW_MAIN_END, NULL);
    news_text = text(picture, 400, BAR_RIGHT - SIGNAL_W - 12 - 400, BAR, &ui_font_28, UI_SMALL);
    lv_obj_set_style_text_align(news_text, LV_TEXT_ALIGN_RIGHT, 0);

    for (int i = 0; i < PLACES; ++i) {
        column_t *const c = &columns[i];
        const int x = i * COLUMN;
        c->name = text(tanks, x + 6, COLUMN - 12, NAME, &ui_font_32, UI_TEXT);
        c->more = text(tanks, x + 6, COLUMN - 12, MORE, &ui_font_28, UI_SMALL);
        lv_obj_set_height(c->name, ui_font_32.line_height); // of one line. What is too long ends with dots
        lv_obj_set_height(c->more, ui_font_28.line_height);
        lv_label_set_long_mode(c->name, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_long_mode(c->more, LV_LABEL_LONG_MODE_DOTS);
        c->number = text(tanks, x, 0, NUMBER, &ui_font_104, UI_TEXT);
        lv_obj_set_style_text_letter_space(c->number, -2, 0);
        c->percent = text(tanks, x, 0, NUMBER - 34, &ui_font_44, UI_TEXT);
        lv_label_set_text(c->percent, "%");
        c->left = text(tanks, x, 0, NUMBER - 2, &ui_font_28, UI_SMALL);
        lv_label_set_text(c->left, "left");
        lv_obj_update_layout(tanks);

        c->outline = ui_outline(tanks, x + TANK_X, TANK_Y, TANK_W, TANK_H, RADIUS);
        c->plus = ui_plus(c->outline, TANK_W / 2 - 32, TANK_H / 2 - 32, 64, 6);
        c->mark = text(tanks, x, COLUMN, TANK_Y + TANK_H / 2 + 13, &ui_font_36, UI_TEXT);
        lv_label_set_text(c->mark, "Reset");
        c->empty = ui_box(tanks, x + TANK_X, TANK_Y, TANK_W, TANK_H, UI_BACKGROUND);
        lv_obj_set_style_radius(c->empty, RADIUS, 0);
        c->window = ui_box(tanks, x + TANK_X, TANK_Y, TANK_W, 0, UI_BACKGROUND);
        lv_obj_set_style_bg_opa(c->window, LV_OPA_TRANSP, 0);
        c->level = ui_box(c->window, 0, 0, TANK_W, TANK_H, UI_BLUE);
        lv_obj_set_style_radius(c->level, RADIUS, 0);
        c->gap = ui_box(tanks, x + TANK_X - 12, TANK_Y, TANK_W + 24, 10, UI_BACKGROUND);
        c->line = ui_box(tanks, x + TANK_X - 12, TANK_Y, TANK_W + 24, 6, UI_TEXT);
        lv_obj_set_style_radius(c->line, 3, 0);

        c->first = text(tanks, x, COLUMN, FIRST, &ui_font_28, UI_SMALL);
        c->second = text(tanks, x, COLUMN, SECOND, &ui_font_36, UI_TEXT);
    }
    refresh(NULL);
    lv_timer_create(refresh, 200, NULL);
    lv_screen_load(screen);
}
