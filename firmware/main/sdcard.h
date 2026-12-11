/*
 * microSD card: mounted read-only-in-practice at BSP_SD_MOUNT_POINT ("/sdcard") once Wi-Fi is up.
 * Files are served by the web server under GET /sd/...
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

void sdcard_start(void);
/* Format on the next boot if the card cannot be mounted (FAT32; erases it) */
void sdcard_request_format(void);
bool sdcard_mounted(void);
/* Appends one "sd ..." line describing the card (or why there is none) */
void sdcard_status(char *out, size_t size);
