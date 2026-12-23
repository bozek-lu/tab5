/*
 * Dashboard UI that follows the device's orientation (landscape 1280x720 or portrait 720x1280), in three
 * views over the same data: Bento (tiles), Board (what comes next) and Words (sentences). Settings open from
 * "homepi" in the header.
 * Tapping a tile, topic or coloured phrase opens a details panel.
 */
#pragma once

#include <stdbool.h>

#include "cJSON.h"
#include "homepi.h"
#include "lvgl.h"

/** Build the UI and start its timers. LVGL lock held. docs stays owned by the caller. */
void ui_init(lv_display_t *disp, homepi_docs_t *docs);

/** Piano songs (title, file, seconds...), newest first; caller frees the array only. LVGL lock held. */
cJSON **ui_songs(int *n);

/** New data arrived in docs. LVGL lock held. */
void ui_refresh(void);

/* Remote control (thread-safe: they only queue work for the LVGL timer) */
void ui_scroll_to(int y);
/* Scroll by dy pixels (positive = further down), e.g. from a mouse wheel on the web page */
void ui_scroll_by(int dy);
/* What the screen shows, for screenshots: the red camera warning while it covers the screen */
lv_obj_t *ui_shown_object(void);
/* A picture of it, with a guest Wi-Fi code covered up (hold the LVGL lock; free with lv_draw_buf_destroy()) */
lv_draw_buf_t *ui_snapshot(void);
void ui_force_rotation(int deg); /* -1: follow the motion sensor */
/* Dashboard view by name: "bento", "board" or "words" (any case); false for an unknown name */
bool ui_set_view(const char *name);
/* "big" (Living room text size) or "normal"; applied on the next tick */
bool ui_set_size(const char *name);
const char *ui_view_name(void);
int ui_rotation_deg(void);
/* "ok", "waiting" (nothing came in yet) or "offline"; any task */
const char *ui_homepi_state(void);
/* A reminder covers the screen; any task */
bool ui_reminder_shown(void);
/* The backlight is off to save the battery (Settings: screen off on battery); any task */
bool ui_screen_dark(void);
bool ui_rotation_forced(void);
