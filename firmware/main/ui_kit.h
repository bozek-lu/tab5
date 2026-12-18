/*
 * Colours and small drawing helpers shared by the screens (ui.c, practice.c).
 */
#pragma once

#include "lvgl.h"

/* "Graphite": warm dark greys with an amber accent */
#define C_BG        lv_color_hex(0x151412)
#define C_PANEL     lv_color_hex(0x211f1c)
#define C_PANEL2    lv_color_hex(0x2b2824)
#define C_LINE      lv_color_hex(0x3a3631)
#define C_TEXT      lv_color_hex(0xf3ede4)
#define C_MUTED     lv_color_hex(0xa39a8c)
#define C_ACCENT    lv_color_hex(0xf2a93b)
#define C_ON_ACCENT lv_color_hex(0x2b1c06) /* text on an accent fill */
#define C_OK        lv_color_hex(0x8fd07f)
#define C_WARN      lv_color_hex(0xff8a4c)
#define C_BAD       lv_color_hex(0xff6b5e)
#define C_PURPLE    lv_color_hex(0xc39bff)

#define HEADER_H 64
#define MARGIN   20
#define GAP      16

/* Inner parts of a tile: not clickable, so a tap anywhere lands on the tile itself */
static inline void passive(lv_obj_t *o)
{
	lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
}

static inline lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t bg, int radius)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_color(o, bg, 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(o, radius, 0);
	passive(o);
	return o;
}

static inline lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x, int y, const char *t)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, t ? t : "");
	lv_obj_set_pos(l, x, y);
	passive(l);
	return l;
}

static inline lv_obj_t *text_right(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x_from_right, int y,
                            const char *t)
{
	lv_obj_t *l = text(parent, font, color, 0, 0, t);
	lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -x_from_right, y);
	return l;
}

static inline lv_obj_t *text_clip(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x, int y, int width,
                           const char *t)
{
	lv_obj_t *l = text(parent, font, color, x, y, t);
	/* one line high, or LVGL wraps instead of cutting with "..." */
	lv_obj_set_size(l, width, lv_font_get_line_height(font));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	return l;
}

/* Accent-coloured button with centred text */
static inline lv_obj_t *button(lv_obj_t *parent, const lv_font_t *font, const char *t, lv_event_cb_t clicked)
{
	lv_obj_t *b = lv_obj_create(parent);
	lv_obj_remove_style_all(b);
	lv_obj_set_style_radius(b, 10, 0);
	lv_obj_set_style_bg_color(b, C_LINE, 0);
	lv_obj_set_style_bg_color(b, C_PANEL2, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(b, C_ACCENT, 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(b, clicked, LV_EVENT_CLICKED, NULL);
	lv_obj_center(text(b, font, C_TEXT, 0, 0, t));
	return b;
}
