/* LVGL's memory in PSRAM. LVGL allocates through malloc(), and ESP-IDF keeps allocations of up to 64 bytes
 * (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL) in internal RAM. LVGL makes thousands of those (objects, styles, and an
 * entry per glyph and kerning pair in every Tiny TTF font), and they used up the internal RAM that Wi-Fi, the SD
 * card and the camera need: each new font size cost 10-30 KB of it. LVGL's own buffers never go to DMA from
 * internal RAM (the display buffers are allocated by the BSP), so all of it can live in PSRAM.
 * Linked with --wrap (CMakeLists.txt); lv_free_core() stays free(), which takes memory of either kind. */

#include <stddef.h>
#include <stdlib.h>
#include "esp_heap_caps.h"

void *__wrap_lv_malloc_core(size_t size)
{
	void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	return p ? p : malloc(size); /* PSRAM full: internal rather than nothing */
}

void *__wrap_lv_realloc_core(void *p, size_t size)
{
	void *q = heap_caps_realloc(p, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	return q || !size ? q : realloc(p, size);
}
