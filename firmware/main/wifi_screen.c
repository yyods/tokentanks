#include "wifi_screen.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bsp/esp-bsp.h"
#include "esp_timer.h"
#include "network.h"
#include "touch.h"
#include "ui.h"

static const lv_font_t *const big = &ui_font_28, *const small = &ui_font_20;

typedef enum { LIST, NAME, PASSWORD, WITHOUT_PASSWORD, JOINING, DONE } view_t;
static view_t view;
static lv_obj_t *screen, *before;
static lv_timer_t *timer;
static lv_obj_t *title, *message, *list, *field, *keys, *go; // parts of the present view

static network_found_t found[NETWORK_MOST];
static int count;
static bool searching;
static uint32_t moved_at;     // when the list last moved, or got new rows
static bool aimed;            // the list was at rest when the finger landed on a row

static char name[33], password[65];
static network_kind_t kind;
static bool name_typed;       // for a hidden network, or one that the search has missed
static bool visible;          // the password, after "Show"
static int64_t blank_at;      // when the password was last forgotten
static const char *problem;   // why the last attempt failed

static void show(view_t next);

static void forget_password(void)
{
    memset(password, 0, sizeof(password));
    blank_at = esp_timer_get_time();
    visible = false;
}

static void close_screen(void)
{
    network_cancel_join();
    network_choosing(false);
    forget_password();
    lv_timer_delete(timer);
    lv_screen_load(before);
    lv_obj_delete_async(screen); // the button that was pressed is still in use
    screen = NULL;
}

static void join(void)
{
    problem = NULL;
    if (network_join(name, kind == NETWORK_OPEN ? "" : password) == ESP_OK) show(JOINING);
}

// ---- The networks nearby ----

static void on_moved(lv_event_t *unused) { moved_at = lv_tick_get(); }

static void on_landing(lv_event_t *unused) { aimed = lv_tick_elaps(moved_at) > 200; }

static void on_network(lv_event_t *e)
{
    // A tap that only stops the moving list opens nothing. A swipe that has nothing to scroll is no tap either.
    if (!aimed || lv_indev_get_press_moved(lv_indev_active())) return;
    const network_found_t *n = lv_event_get_user_data(e);
    network_status_t net;
    network_get_status(&net);
    strlcpy(name, n->ssid, sizeof(name));
    kind = n->kind;
    name_typed = false;
    problem = NULL;
    forget_password();
    show(net.online && !strcmp(net.ssid, name) ? DONE : kind == NETWORK_OPEN ? WITHOUT_PASSWORD : PASSWORD);
}

static void fill_list(void)
{
    static const char *const notes[] = {
        [NETWORK_PASSWORD] = "", [NETWORK_OPEN] = "no password",
        [NETWORK_USER_NAME] = "needs a user name, not possible here", [NETWORK_UNSUPPORTED] = "too old or unusual, not possible here",
    };
    network_status_t net;
    network_get_status(&net);
    lv_obj_clean(list);
    on_moved(NULL);
    for (int i = 0; i < count; ++i) {
        const network_found_t *n = &found[i];
        const bool possible = n->kind == NETWORK_PASSWORD || n->kind == NETWORK_OPEN;
        lv_obj_t *row = ui_box(list, 0, 0, lv_pct(100), 64, UI_CARD);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(UI_PRESSED), LV_STATE_PRESSED);
        const int bars = n->signal >= -60 ? 4 : n->signal >= -70 ? 3 : n->signal >= -80 ? 2 : 1;
        for (int b = 0; b < 4; ++b) ui_box(row, 20 + b * 9, 38 - b * 7, 6, 8 + b * 7, b < bars ? UI_TEXT : UI_PRESSED);
        lv_obj_t *text = ui_label(row, 76, 13, n->ssid, big, possible ? UI_TEXT : UI_SMALL);
        lv_obj_set_size(text, possible ? 700 : 440, 37);
        lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_DOTS);
        const char *note = strcmp(net.ssid, n->ssid) ? notes[n->kind] : net.online ? "connected" : "saved";
        lv_obj_align(ui_label(row, 0, 0, note, small, UI_SMALL), LV_ALIGN_RIGHT_MID, -20, 0);
        if (!possible) continue;
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, on_landing, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(row, on_network, LV_EVENT_CLICKED, (void *)n);
    }
}

static void on_close(lv_event_t *unused) { close_screen(); }

static void on_search(lv_event_t *unused)
{
    problem = NULL;
    searching = true;
    network_search();
}

static void on_other(lv_event_t *unused)
{
    name[0] = '\0';
    kind = NETWORK_PASSWORD;
    name_typed = true;
    problem = NULL;
    show(NAME);
}

static void show_list(void)
{
    ui_label(screen, 32, 25, "Wi-Fi", big, UI_TEXT);
    message = ui_label(screen, 136, 33, "", small, UI_SMALL);
    ui_button(screen, 916, 12, 92, 64, LV_SYMBOL_CLOSE, UI_BUTTON, on_close);
    list = ui_box(screen, 16, 92, 992, 416, UI_BACKGROUND);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE); // so that it scrolls wherever the finger lands
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_add_event_cb(list, on_moved, LV_EVENT_SCROLL, NULL);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_style_width(list, 6, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(list, lv_color_hex(UI_BORDER), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    ui_button(screen, 16, 524, 240, 64, "Search again", UI_BUTTON, on_search);
    ui_button(screen, 272, 524, 240, 64, "Other network", UI_BUTTON, on_other);
    ui_label(screen, 532, 531, "The panel uses 2.4 GHz networks only.\niPhone hotspot: turn on \"Maximize Compatibility\".", small, UI_SMALL);
    fill_list();
}

static void watch_list(void)
{
    if (searching) {
        const int n = network_get_found(found);
        if (n >= 0) {
            searching = false;
            count = n;
            fill_list();
        }
    }
    network_status_t net;
    network_get_status(&net);
    lv_label_set_text(message, problem ? problem : !net.ready ? net.text : searching ? "Searching..." : count ? "Tap a network to join it." : "No network found");
    lv_obj_set_style_text_color(message, lv_color_hex(problem ? UI_AMBER : UI_SMALL), 0);
}

// ---- Typing ----

// All 95 characters that a password can contain. A blank is a gap, and each row is 22 units wide.
#define TOP_ROW "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n"
#define BOTTOM_ROW(other) other, "space", LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, ""
#define CAPITALS(shift) {TOP_ROW, "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "-", "\n", \
    " ", "A", "S", "D", "F", "G", "H", "J", "K", "L", " ", "_", "\n", shift, "Z", "X", "C", "V", "B", "N", "M", ".", "@", "\n", BOTTOM_ROW("#+=")}

enum { SMALL, ONE_CAPITAL, ALL_CAPITALS, SIGNS };
static const char *const pages[][56] = {
    [SMALL] = {TOP_ROW, "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "-", "\n",
        " ", "a", "s", "d", "f", "g", "h", "j", "k", "l", " ", "_", "\n", "Shift", "z", "x", "c", "v", "b", "n", "m", ".", "@", "\n", BOTTOM_ROW("#+=")},
    [ONE_CAPITAL] = CAPITALS("Shift"),
    [ALL_CAPITALS] = CAPITALS("CAPS"),
    [SIGNS] = {TOP_ROW, "!", "\"", "#", "$", "%", "&", "'", "(", ")", "*", "+", "\n",
        ",", "-", ".", "/", ":", ";", "<", "=", ">", "?", "@", "\n", " ", "[", "\\", "]", "^", "_", "`", "{", "|", "}", "~", " ", "\n", BOTTOM_ROW("abc")},
};
static int page;

static void set_page(int next)
{
    page = next;
    lv_buttonmatrix_ctrl_t control[sizeof(pages[0]) / sizeof(pages[0][0])];
    int n = 0;
    for (const char *const *k = pages[page]; **k; ++k) {
        if (**k == '\n') continue;
        control[n++] = !strcmp(*k, " ") ? LV_BUTTONMATRIX_CTRL_WIDTH_1 | LV_BUTTONMATRIX_CTRL_HIDDEN
            // A character counts when the finger leaves, and until then it is shown above the finger
            : !(*k)[1] ? LV_BUTTONMATRIX_CTRL_WIDTH_2 | LV_BUTTONMATRIX_CTRL_POPOVER | LV_BUTTONMATRIX_CTRL_NO_REPEAT
            : !strcmp(*k, "space") ? LV_BUTTONMATRIX_CTRL_WIDTH_14 | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT
            : (unsigned char)**k >= 0x80 ? LV_BUTTONMATRIX_CTRL_WIDTH_2 // backspace and arrows: at once, and again while they are held
            : LV_BUTTONMATRIX_CTRL_WIDTH_4 | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT
                | (page == ONE_CAPITAL || page == ALL_CAPITALS ? LV_BUTTONMATRIX_CTRL_CHECKED : 0);
    }
    lv_buttonmatrix_set_map(keys, pages[page]);
    lv_buttonmatrix_set_ctrl_map(keys, control);
}

static void on_key(lv_event_t *unused)
{
    const char *key = lv_buttonmatrix_get_button_text(keys, lv_buttonmatrix_get_selected_button(keys));
    if (!key) return;
    if (!strcmp(key, LV_SYMBOL_BACKSPACE)) lv_textarea_delete_char(field);
    else if (!strcmp(key, LV_SYMBOL_LEFT)) lv_textarea_cursor_left(field);
    else if (!strcmp(key, LV_SYMBOL_RIGHT)) lv_textarea_cursor_right(field);
    else if (!strcmp(key, "#+=")) set_page(SIGNS);
    else if (!strcmp(key, "abc") || !strcmp(key, "CAPS")) set_page(SMALL);
    else if (!strcmp(key, "Shift")) set_page(page + 1);
    else {
        lv_textarea_add_text(field, strcmp(key, "space") ? key : " ");
        if (page == ONE_CAPITAL) set_page(SMALL);
    }
}

static void on_typed(lv_event_t *unused)
{
    const char *text = lv_textarea_get_text(field);
    if (view == NAME) {
        strlcpy(name, text, sizeof(name));
        ui_enable(go, name[0]);
        return;
    }
    strlcpy(password, text, sizeof(password));
    // Only a network whose name was typed may turn out to have no password
    ui_enable(go, network_valid(name, password) && (password[0] || name_typed));
}

static void on_go(lv_event_t *unused)
{
    if (view == NAME) show(PASSWORD);
    else join();
}

static void on_back(lv_event_t *unused)
{
    problem = NULL;
    forget_password();
    show(view == PASSWORD && name_typed ? NAME : LIST);
}

static void on_show(lv_event_t *e)
{
    visible = !visible;
    lv_textarea_set_password_mode(field, !visible);
    lv_label_set_text(lv_obj_get_child(lv_event_get_target(e), 0), visible ? "Hide" : "Show");
}

// The name of the network may be Thai. Only ui_set_text() knows where its marks belong
static void set_title(const char *format)
{
    char text[96];
    lv_snprintf(text, sizeof(text), format, name);
    ui_set_text(title, text);
}

static void show_typing(void)
{
    const bool secret = view == PASSWORD;
    ui_button(screen, 16, 12, 92, 64, LV_SYMBOL_LEFT, UI_BUTTON, on_back);
    title = ui_label(screen, 132, 25, "Name of the network", big, UI_TEXT);
    if (secret) set_title("Password for %s");
    lv_obj_set_size(title, 860, 37);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);

    field = lv_textarea_create(screen);
    lv_obj_remove_style_all(field);
    lv_obj_set_pos(field, 16, 88);
    lv_obj_set_size(field, secret ? 668 : 816, 60);
    lv_obj_set_style_bg_color(field, lv_color_hex(UI_CARD), 0);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(field, 8, 0);
    lv_obj_set_style_border_width(field, 1, 0);
    lv_obj_set_style_border_color(field, lv_color_hex(UI_BORDER), 0);
    lv_obj_set_style_pad_hor(field, 16, 0);
    lv_obj_set_style_pad_top(field, 10, 0);
    lv_obj_set_style_pad_bottom(field, 11, 0);
    lv_obj_set_style_text_font(field, big, 0);
    lv_obj_set_style_text_color(field, lv_color_hex(UI_TEXT), 0);
    lv_obj_set_style_border_side(field, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_width(field, 3, LV_PART_CURSOR);
    lv_obj_set_style_border_color(field, lv_color_hex(UI_BLUE), LV_PART_CURSOR);
    lv_obj_set_style_anim_duration(field, 500, LV_PART_CURSOR);
    lv_textarea_set_one_line(field, true);
    lv_textarea_set_max_length(field, secret ? sizeof(password) - 1 : sizeof(name) - 1);
    lv_textarea_set_password_show_time(field, 0); // the key above the finger is enough
    lv_textarea_set_password_mode(field, secret && !visible);
    lv_textarea_set_text(field, secret ? password : name);
    lv_obj_add_state(field, LV_STATE_FOCUSED);
    lv_obj_add_event_cb(field, on_typed, LV_EVENT_VALUE_CHANGED, NULL);

    if (secret) ui_button(screen, 700, 88, 132, 60, visible ? "Hide" : "Show", UI_BUTTON, on_show);
    go = ui_button(screen, 848, 88, 160, 60, secret ? "Join" : "Next", UI_BLUE, on_go);
    message = ui_label(screen, 20, 160, !secret ? "Small and capital letters are different." : problem ? problem
        : name_typed ? "At least 8 characters. Leave it empty if the network has no password." : "At least 8 characters.",
        small, problem ? UI_AMBER : UI_SMALL);

    keys = lv_buttonmatrix_create(screen);
    lv_obj_remove_style_all(keys);
    lv_obj_remove_flag(keys, LV_OBJ_FLAG_CLICK_FOCUSABLE); // the cursor stays in the field
    lv_obj_set_pos(keys, 8, 196);
    lv_obj_set_size(keys, 1008, 396);
    lv_obj_set_style_pad_gap(keys, 6, 0);
    lv_obj_set_style_radius(keys, 8, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(keys, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(keys, lv_color_hex(UI_BUTTON), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(keys, lv_color_hex(UI_BLUE), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(keys, lv_color_hex(UI_PRESSED), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_font(keys, big, LV_PART_ITEMS);
    lv_obj_set_style_text_color(keys, lv_color_hex(UI_TEXT), LV_PART_ITEMS);
    lv_obj_add_event_cb(keys, on_key, LV_EVENT_VALUE_CHANGED, NULL);
    set_page(SMALL);
    on_typed(NULL);
}

// ---- Joining, and the result ----

// One wrong tap must not cost the saved network.
static void show_without_password(void)
{
    network_status_t net;
    network_get_status(&net);
    const bool replaces = net.ssid[0] && strcmp(net.ssid, name);
    title = ui_label(screen, 62, 120, "", big, UI_TEXT);
    set_title("Join %s?");
    lv_obj_set_width(title, 900);
    char text[192];
    lv_snprintf(text, sizeof(text), "This network has no password. Others nearby can read what is sent to the panel.%s%s%s",
                replaces ? "\nIf it works, it takes the place of " : "", replaces ? net.ssid : "", replaces ? "." : "");
    message = ui_label(screen, 62, 236, text, small, UI_SMALL);
    lv_obj_set_width(message, 900);
    lv_obj_set_style_text_line_space(message, 12, 0);
    ui_button(screen, 62, 460, 200, 64, "Join", UI_BLUE, on_go);
    ui_button(screen, 278, 460, 200, 64, "Back", UI_BUTTON, on_back);
}

static void on_cancel(lv_event_t *unused)
{
    if (network_cancel_join()) show(kind == NETWORK_OPEN ? LIST : PASSWORD);
}

static void show_joining(void)
{
    title = ui_label(screen, 62, 220, "", big, UI_TEXT);
    set_title("Connecting to %s...");
    lv_obj_set_width(title, 900);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    ui_button(screen, 412, 320, 200, 64, "Cancel", UI_BUTTON, on_cancel);
}

static void watch_joining(void)
{
    const network_join_t result = network_get_join();
    if (result == JOIN_RUNNING) return;
    problem = result == JOIN_DONE ? NULL : network_join_text(result);
    if (result != JOIN_DONE && result != JOIN_NOT_SAVED) {
        show(kind == NETWORK_OPEN ? LIST : PASSWORD);
        return;
    }
    forget_password();
    show(DONE);
}

static void show_done(void)
{
    network_choosing(false); // from now on, the panel connects again by itself
    title = ui_label(screen, 62, 120, "", big, UI_TEXT);
    set_title(LV_SYMBOL_OK "  Connected to %s");
    lv_obj_set_width(title, 900);
    message = ui_label(screen, 62, 236, "", small, UI_SMALL);
    lv_obj_set_style_text_line_space(message, 12, 0);
    if (problem) ui_label(screen, 62, 400, problem, small, UI_AMBER);
    ui_button(screen, 62, 460, 200, 64, "Done", UI_BLUE, on_close);
}

static void watch_done(void)
{
    network_status_t net;
    network_get_status(&net);
    set_title(net.online ? LV_SYMBOL_OK "  Connected to %s" : "Not connected to %s");
    if (!net.online) {
        lv_label_set_text(message, "The panel tries again by itself.");
        return;
    }
    char clock[48] = "not there yet";
    const time_t now = network_time();
    struct tm local;
    if (now) strftime(clock, sizeof(clock), "%A, %d %B %Y, %H:%M:%S %Z", localtime_r(&now, &local));
    lv_label_set_text_fmt(message, "Address: %s\nSignal: %s\nInternet time: %s", net.address, network_signal_text(net.signal), clock);
}

// ---- The screen ----

static void show(view_t next)
{
    view = next;
    lv_obj_clean(screen);
    if (view == LIST) show_list();
    else if (view == WITHOUT_PASSWORD) show_without_password();
    else if (view == JOINING) show_joining();
    else if (view == DONE) show_done();
    else show_typing();
    ui_cover(screen);
}

static void tick(lv_timer_t *unused)
{
    network_status_t net;
    network_get_status(&net);
    if (lv_display_get_inactive_time(NULL) > 5 * 60 * 1000 && view != JOINING) { // nobody is here any more
        if (net.ssid[0]) {
            close_screen();
            return;
        }
        forget_password();
        problem = NULL;
        if (view != LIST) show(LIST);
    }
    if (view == LIST) watch_list();
    else if (view == JOINING) watch_joining();
    else if (view == DONE) watch_done();
}

void wifi_screen_open(void)
{
    if (screen) return;
    before = lv_screen_active();
    screen = ui_screen("wifi");
    network_choosing(true);
    count = 0;
    forget_password();
    on_search(NULL);
    show(LIST);
    lv_screen_load(screen);
    lv_display_trigger_activity(NULL); // the five minutes in tick() start now
    timer = lv_timer_create(tick, 200, NULL);
}

bool wifi_screen_private(void)
{
    touch_status_t touch;
    touch_get_status(&touch);
    // The key under the finger is shown before its character is in the password.
    return screen && (password[0] || view == PASSWORD) && touch.by_hand > blank_at;
}

const char *wifi_screen_command(const char *line)
{
    const char *answer = "ok";
    if (strcmp(line, "wifi-screen") && strncmp(line, "typed ", 6)) return NULL;
    if (!bsp_display_lock(2000)) return "error the display is busy";
    if (line[0] == 'w') wifi_screen_open();
    else {
        const char *text = screen && (view == NAME || view == PASSWORD) ? lv_textarea_get_text(field) : "";
        if (strcmp(text, line + 6)) {
            printf("@%s\n", wifi_screen_private() ? "It stays secret, because a person has typed it." : text);
            answer = "error the field contains something else";
        }
    }
    bsp_display_unlock();
    return answer;
}
