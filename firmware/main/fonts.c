#include "fonts.h"

#include <stdint.h>

extern const uint8_t montserrat_start[] asm("_binary_Montserrat_Medium_ttf_start");
extern const uint8_t montserrat_end[] asm("_binary_Montserrat_Medium_ttf_end");
extern const uint8_t dejavu_start[] asm("_binary_DejaVuSans_ttf_start");
extern const uint8_t dejavu_end[] asm("_binary_DejaVuSans_ttf_end");
extern const uint8_t mono_start[] asm("_binary_IBMPlexMono_Regular_ttf_start");
extern const uint8_t mono_end[] asm("_binary_IBMPlexMono_Regular_ttf_end");

const lv_font_t *font_14, *font_15, *font_17, *font_20, *font_22, *font_26, *font_34, *font_44, *font_80,
	*font_clock, *font_clock_s;
const lv_font_t *font_symbols, *font_gear;
const lv_font_t *font_mono_20, *font_mono_64;
const lv_font_t *font_huge, *font_60, *font_mono_32, *font_mono_112;

static const lv_font_t *text_font(int px)
{
	return lv_tiny_ttf_create_data_ex(montserrat_start, montserrat_end - montserrat_start, px,
	                                  LV_FONT_KERNING_NORMAL, 128);
}

void fonts_init(void)
{
	font_14 = text_font(14);
	font_15 = text_font(15);
	font_17 = text_font(17);
	font_20 = text_font(20);
	font_22 = text_font(22);
	font_26 = text_font(26);
	font_34 = text_font(34);
	font_44 = text_font(44);
	font_80 = text_font(80); /* Spotlight, when a value is too wide for the clock size */
	font_clock = text_font(130);
	font_clock_s = text_font(106); /* four tiles in a row: Bento, landscape */
	font_symbols = lv_tiny_ttf_create_data_ex(dejavu_start, dejavu_end - dejavu_start, 56, LV_FONT_KERNING_NONE, 8);
	font_gear = lv_tiny_ttf_create_data_ex(dejavu_start, dejavu_end - dejavu_start, 26, LV_FONT_KERNING_NONE, 2);
}

/* IBM Plex Mono for the Term view (one width per character, so columns line up); made the first time the view
 * is shown, since its glyph caches take internal RAM */
void fonts_mono_init(void)
{
	if (!font_mono_20) {
		font_mono_20 = lv_tiny_ttf_create_data_ex(mono_start, mono_end - mono_start, 20, LV_FONT_KERNING_NONE, 128);
		font_mono_64 = lv_tiny_ttf_create_data_ex(mono_start, mono_end - mono_start, 64, LV_FONT_KERNING_NONE, 12);
	}
}

/* The Living room text size: made the first time it is shown, like the fixed-width font */
void fonts_big_init(bool mono)
{
	if (!font_huge) {
		font_huge = lv_tiny_ttf_create_data_ex(montserrat_start, montserrat_end - montserrat_start, 200,
		                                       LV_FONT_KERNING_NORMAL, 12);
		font_60 = text_font(60); /* Words, when 80 does not fit (portrait) */
	}
	if (mono && !font_mono_32) {
		font_mono_32 = lv_tiny_ttf_create_data_ex(mono_start, mono_end - mono_start, 32, LV_FONT_KERNING_NONE, 96);
		font_mono_112 = lv_tiny_ttf_create_data_ex(mono_start, mono_end - mono_start, 112, LV_FONT_KERNING_NONE, 12);
	}
}
