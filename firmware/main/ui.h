#pragma once
#include "lvgl.h"

// Colors, fonts and parts that all screens share (PRD 6.6).
// The display has 65,536 colors. These are the nearest ones that keep the tint of the design's colors. LVGL would only
// cut off what does not fit, and then the dark ones look green.
enum {
    UI_BACKGROUND = 0x101010, UI_CARD = 0x181C20, UI_BUTTON = 0x303438, UI_PRESSED = 0x485058, UI_BORDER = 0x707C80,
    UI_TEXT = 0xE8ECE8, UI_SMALL = 0xA0A4A0, UI_SOFT = 0xC8D0D0, UI_PART = 0x98A0A0, UI_FREE = 0x889498,
    UI_BLUE = 0x308CE8, UI_AMBER = 0xF8B010, UI_RED = 0xD83C38,
};

extern const uint32_t ui_tank_colors[][2]; // of the level and of the empty part, by the look of a tank (rules.h)

// Inter, made by tools/make_fonts.py. Regular: 20 to 28. Medium: 24m, 28m and all from 32 on. Thai: 20, 24, 26, 28, 28m
// and 32. LVGL's symbols: 20 and 28. 44 has nothing but %, 48 has %, digits and a dash, 104 has digits and a dash.
extern const lv_font_t ui_font_20, ui_font_22, ui_font_24, ui_font_24m, ui_font_26, ui_font_28, ui_font_28m, ui_font_32,
    ui_font_36, ui_font_42, ui_font_44, ui_font_48, ui_font_104;
bool ui_thai_glyph(const lv_font_t *font, lv_font_glyph_dsc_t *glyph, uint32_t letter, uint32_t next); // the fonts with Thai use it

lv_obj_t *ui_screen(const char *name); // the name is for the debug command "look"
lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color);
lv_obj_t *ui_label(lv_obj_t *parent, int x, int y, const char *text, const lv_font_t *font, uint32_t color);
// The same, but placed by its baseline, because LVGL and the design disagree about the height of a line
lv_obj_t *ui_text(lv_obj_t *parent, int x, int baseline, const char *text, const lv_font_t *font, uint32_t color);
lv_obj_t *ui_outline(lv_obj_t *parent, int x, int y, int w, int h, int radius); // dashed, of a tank without a number
lv_obj_t *ui_plus(lv_obj_t *parent, int x, int y, int size, int thickness);
// Every text that may hold Thai has to go through this one, or through the ones above
void ui_set_text(lv_obj_t *label, const char *text); // LVGL would draw it again even if it is the same
void ui_show(lv_obj_t *o, bool on);
// The main button of a screen is blue, all others are UI_BUTTON. A disabled one is dim.
lv_obj_t *ui_button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, uint32_t color, lv_event_cb_t clicked);
void ui_enable(lv_obj_t *button, bool on);
void ui_cover(lv_obj_t *screen); // after a change: for 0.4 s, no tap reaches what has just come up under the finger
