#include "fonts.h"

#include <stdint.h>

extern const uint8_t montserrat_start[] asm("_binary_Montserrat_Medium_ttf_start");
extern const uint8_t montserrat_end[] asm("_binary_Montserrat_Medium_ttf_end");
extern const uint8_t dejavu_start[] asm("_binary_DejaVuSans_ttf_start");
extern const uint8_t dejavu_end[] asm("_binary_DejaVuSans_ttf_end");

const lv_font_t *font_14, *font_15, *font_17, *font_20, *font_22, *font_26, *font_34, *font_44, *font_80,
	*font_clock;
const lv_font_t *font_symbols, *font_gear;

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
	font_symbols = lv_tiny_ttf_create_data_ex(dejavu_start, dejavu_end - dejavu_start, 56, LV_FONT_KERNING_NONE, 8);
	font_gear = lv_tiny_ttf_create_data_ex(dejavu_start, dejavu_end - dejavu_start, 26, LV_FONT_KERNING_NONE, 2);
}
