/*
 * Things worth telling homepi about (camera watched, locked, battery low, updates, restarts).
 * Numbered across restarts (NVS); the last EVENTS_KEEP are kept in memory for GET /events.json?after=N
 * and every event is appended to the SD card (/sdcard/tab5/events.jsonl), which also refills the
 * memory copy after a restart: nothing is lost while homepi is away or the Tab5 restarts.
 */
#pragma once

#include <stdint.h>

#define EVENTS_KEEP 64

/* type: short machine name ("camera_on"); text: one line for people */
void events_add(const char *type, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Call once the SD card is mounted: reloads recent events and writes the ones from before the mount */
void events_sd_ready(void);
/* {"last":N,"events":[{"seq","time","uptime","type","text"}...]} with seq > after; free() the result */
char *events_json(uint32_t after);
uint32_t events_last(void);
