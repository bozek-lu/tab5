/*
 * TrueType fonts rendered on the device (LVGL Tiny TTF), so any size and Polish letters work.
 * Montserrat for text, DejaVu Sans for weather symbols. Call fonts_init() with the LVGL lock held.
 */
#pragma once

#include "lvgl.h"

extern const lv_font_t *font_14, *font_15, *font_17, *font_20, *font_22, *font_26, *font_34, *font_44,
	*font_80, *font_clock, *font_clock_s;
extern const lv_font_t *font_symbols; /* DejaVu Sans, 56 px: ☀ ☁ ☂ ❄ ⚡ */
extern const lv_font_t *font_gear;    /* DejaVu Sans, 26 px: ⚙ for Settings */
extern const lv_font_t *font_mono_20, *font_mono_64; /* IBM Plex Mono (Term view), after fonts_mono_init() */
/* Living-room sizes, after fonts_big_init(): Montserrat 200 (clock) and 60, Plex Mono 32 and 112 (with mono true) */
extern const lv_font_t *font_huge, *font_60, *font_mono_32, *font_mono_112;
void fonts_mono_init(void);
void fonts_big_init(bool mono);

void fonts_init(void);
