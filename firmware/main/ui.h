/*
 * Dashboard UI: scrolling page of tiles that follows the device's orientation (landscape 1280x720
 * or portrait 720x1280). Tapping a tile opens a details panel. Design after docs/home.png.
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
void ui_force_rotation(int deg); /* -1: follow the motion sensor */
int ui_rotation_deg(void);
/* The backlight is off to save the battery (see SCREEN_OFF_SECONDS); any task */
bool ui_screen_dark(void);
bool ui_rotation_forced(void);
