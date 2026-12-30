#include "ui.h"

#include <string.h>

#include "rules.h"
#include "thai.h"

const uint32_t ui_tank_colors[][2] = {
    [TANK_BLUE] = {UI_BLUE, 0x102840}, [TANK_AMBER] = {UI_AMBER, 0x382C10}, [TANK_RED] = {UI_RED, 0x381818}, [TANK_GRAY] = {UI_BORDER, 0x282C30},
};

lv_obj_t *ui_screen(const char *name)
{
    lv_obj_t *o = lv_obj_create(NULL);
    lv_obj_set_user_data(o, (void *)name);
    lv_obj_set_style_bg_color(o, lv_color_hex(UI_BACKGROUND), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *ui_label(lv_obj_t *parent, int x, int y, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *o = lv_label_create(parent);
    ui_set_text(o, text);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    return o;
}

lv_obj_t *ui_text(lv_obj_t *parent, int x, int baseline, const char *text, const lv_font_t *font, uint32_t color)
{
    return ui_label(parent, x, baseline - (font->line_height - font->base_line), text, font, color);
}

static void dash(lv_layer_t *layer, int x, int y, int width, int height)
{
    if (y > layer->_clip_area.y2 || y + height <= layer->_clip_area.y1) return; // LVGL draws the screen in 12 strips
    lv_draw_fill_dsc_t d;
    lv_draw_fill_dsc_init(&d);
    d.color = lv_color_hex(UI_PRESSED);
    lv_draw_fill(layer, &d, &(lv_area_t){x, y, x + width - 1, y + height - 1});
}

// LVGL has no dashed frame. The dashes are 6 px long, with gaps of 4 px or a little less, and each round corner has one in
// its middle.
static void draw_outline(lv_event_t *e)
{
    lv_layer_t *const layer = lv_event_get_layer(e);
    const int radius = (int)(intptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int width = lv_area_get_width(&a) - 2 * radius, height = lv_area_get_height(&a) - 2 * radius;
    const int across = (width + 13) / 10, down = (height + 13) / 10;
    for (int i = 0; i < across; ++i) {
        const int x = a.x1 + radius + i * (width - 6) / LV_MAX(across - 1, 1);
        dash(layer, x, a.y1, 6, 2);
        dash(layer, x, a.y2 - 1, 6, 2);
    }
    for (int i = 0; i < down; ++i) {
        const int y = a.y1 + radius + i * (height - 6) / LV_MAX(down - 1, 1);
        dash(layer, a.x1, y, 2, 6);
        dash(layer, a.x2 - 1, y, 2, 6);
    }

    lv_draw_arc_dsc_t corner;
    lv_draw_arc_dsc_init(&corner);
    corner.color = lv_color_hex(UI_PRESSED);
    corner.width = 2;
    corner.radius = radius;
    for (int i = 0; i < 4; ++i) { // from the lower right one on, clockwise
        corner.center.x = i == 1 || i == 2 ? a.x1 + radius : a.x2 + 1 - radius;
        corner.center.y = i >= 2 ? a.y1 + radius : a.y2 + 1 - radius;
        corner.start_angle = i * 90 + 26;
        corner.end_angle = i * 90 + 64;
        lv_draw_arc(layer, &corner);
    }
}

lv_obj_t *ui_outline(lv_obj_t *parent, int x, int y, int w, int h, int radius)
{
    lv_obj_t *const o = ui_box(parent, x, y, w, h, UI_BACKGROUND);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(o, draw_outline, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)radius);
    return o;
}

lv_obj_t *ui_plus(lv_obj_t *parent, int x, int y, int size, int thickness)
{
    lv_obj_t *const o = ui_box(parent, x, y, size, size, UI_BACKGROUND);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    ui_box(o, (size - thickness) / 2, 0, thickness, size, UI_FREE);
    ui_box(o, 0, (size - thickness) / 2, size, thickness, UI_FREE);
    return o;
}

void ui_set_text(lv_obj_t *label, const char *text)
{
    char *const shaped = lv_strdup(text);
    thai_shape(shaped);
    if (strcmp(lv_label_get_text(label), shaped)) lv_label_set_text(label, shaped);
    lv_free(shaped);
}

bool ui_thai_glyph(const lv_font_t *font, lv_font_glyph_dsc_t *glyph, uint32_t letter, uint32_t next)
{
    const int moves = thai_move(&letter);
    if (!lv_font_get_glyph_dsc_fmt_txt(font, glyph, letter, next)) return false;
    if (moves & THAI_RAISED) glyph->ofs_y += font->line_height / 6;
    if (moves & THAI_LEFT) glyph->ofs_x -= font->line_height / (letter < 0x0E48 ? 12 : 7); // a vowel is wider than a tone mark
    return true;
}

void ui_show(lv_obj_t *o, bool on)
{
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *ui_button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, uint32_t color, lv_event_cb_t clicked)
{
    lv_obj_t *o = ui_box(parent, x, y, w, h, color);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_PRESS_LOCK); // a finger that slides off takes the tap back
    lv_obj_set_style_radius(o, 8, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(UI_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_opa(o, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(o, clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_label(o, 0, 0, text, &ui_font_20, color == UI_BLUE ? UI_BACKGROUND : UI_TEXT));
    return o;
}

void ui_enable(lv_obj_t *button, bool on)
{
    if (on) lv_obj_remove_state(button, LV_STATE_DISABLED);
    else lv_obj_add_state(button, LV_STATE_DISABLED);
}

// The second tap of a double tap must not reach the new view, but a tap elsewhere counts at once. When the view has
// changed by itself, a finger may be on its way to something that is gone now, wherever that was.
void ui_cover(lv_obj_t *screen)
{
    lv_point_t p = {512, 300};
    if (lv_indev_active()) lv_indev_get_point(lv_indev_active(), &p);
    const int size = lv_indev_active() ? 120 : 1024;
    lv_obj_t *cover = ui_box(screen, p.x - size / 2, p.y - size / 2, size, size, UI_BACKGROUND);
    lv_obj_set_style_bg_opa(cover, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(cover, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_update_layout(cover); // otherwise it covers nothing before the next redraw
    lv_obj_delete_delayed(cover, 400);
}
