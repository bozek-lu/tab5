/*
 * Front camera (SC202CS, 1280x720 through the P4's ISP) as JPEG frames.
 * The sensor only streams while someone is watching; ui.c then covers the screen in red.
 * It can be blocked, and only on the Tab5 itself (ui.c ignores simulated taps for that switch).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Start streaming (first viewer powers the sensor up); every acquire needs a release */
esp_err_t camera_acquire(void);
void camera_release(void);
/* Next frame as JPEG into out (from jpegenc_alloc_out), turned upright for the screen rotation
 * screen_rot (ui_rotation_deg: how the dashboard is turned, which follows how the Tab5 is held) */
esp_err_t camera_jpeg(uint8_t *out, size_t cap, uint32_t *size, int quality, int screen_rot);
bool camera_live(void);

/* Blocked: the camera refuses to start and a running stream ends. Kept in NVS across restarts. */
bool camera_blocked(void);
void camera_set_blocked(bool blocked);

/* Who is watching, for the on-screen warning (an IP address, "... through homepi") */
void camera_set_viewer(const char *who);
void camera_viewer(char *out, size_t size);
