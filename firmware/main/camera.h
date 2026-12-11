/*
 * Front camera (SC202CS, 1280x720 through the P4's ISP) as JPEG frames.
 * The sensor only streams while someone is watching; ui.c shows "Camera live" meanwhile.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Start streaming (first viewer powers the sensor up); every acquire needs a release */
esp_err_t camera_acquire(void);
void camera_release(void);
/* Next frame as JPEG into out (from jpegenc_alloc_out) */
esp_err_t camera_jpeg(uint8_t *out, size_t cap, uint32_t *size, int quality);
bool camera_live(void);
