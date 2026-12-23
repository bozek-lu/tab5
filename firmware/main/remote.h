/*
 * Remote access over Wi-Fi (LAN only), on port 80:
 *   GET  /            device info (version, uptime, memory, Wi-Fi, rotation)
 *   GET  /log         recent log lines
 *   GET  /screenshot  the screen as a BMP (half size; ?full=1 for 1280x720)
 *   (view-only: nothing remote can press anything on the screen)
 *   POST /scroll?y=   scroll the dashboard to a position (?dy= scrolls by, also inside an open panel)
 *   POST /rotate?deg= 0, 90, 180, 270 or auto (follow the motion sensor)
 *   POST /refresh     read homepi's reminders again now
 *   POST /talk/connect  join the walkie-talkie on homepi (talk.c)
 *   GET  /sd/...      files on the microSD card (folders list name<TAB>size)
 *   POST /ota         new firmware (.bin) in the body, header X-Token: OTA_TOKEN from secrets.h
 */
#pragma once

#include "esp_err.h"

/** Start copying log output into the ring buffer served at /log. Call first thing in app_main. */
void remote_log_init(void);

/** Start the web server (after Wi-Fi is up). */
esp_err_t remote_start(void);
