/* The P4's hardware JPEG encoder, shared by screenshots and the camera (one job at a time). */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "driver/jpeg_encode.h"

/* Buffers the encoder can use (DMA-aligned); free with free() */
void *jpegenc_alloc_in(size_t size);
void *jpegenc_alloc_out(size_t size, size_t *got);
esp_err_t jpegenc_encode(const jpeg_encode_cfg_t *cfg, const uint8_t *in, uint32_t in_size, uint8_t *out,
                         uint32_t out_cap, uint32_t *out_size);
