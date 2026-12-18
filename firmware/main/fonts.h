/*
 * TrueType fonts rendered on the device (LVGL Tiny TTF), so any size and Polish letters work.
 * Montserrat for text, DejaVu Sans for weather symbols. Call fonts_init() with the LVGL lock held.
 */
#pragma once

#include "lvgl.h"

extern const lv_font_t *font_14, *font_15, *font_17, *font_20, *font_22, *font_26, *font_34, *font_44,
	*font_80, *font_clock;
extern const lv_font_t *font_symbols; /* DejaVu Sans, 56 px: ☀ ☁ ☂ ❄ ⚡ */
extern const lv_font_t *font_gear;    /* DejaVu Sans, 26 px: ⚙ for Settings */

void fonts_init(void);
