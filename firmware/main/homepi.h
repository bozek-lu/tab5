/*
 * Data from homepi (the JSON files the Pi writes for its Homepage dashboard, Glances, the piano
 * song list) plus a weather forecast from Open-Meteo. Documents are kept whole (cJSON) so the
 * detail views can show every field; emoji are stripped from all strings when they arrive.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "cJSON.h"

typedef enum {
	SRC_STATUS,     /* status.json: Pi, weather summary, Claude, Pandora */
	SRC_QUICK,      /* Glances quicklook: CPU, memory, load */
	SRC_CONTAINERS, /* Glances containers */
	SRC_FINANCE,    /* finance.json */
	SRC_LOTTO,      /* lotto.json */
	SRC_RECEIPTS,   /* receipts.json */
	SRC_DEVICES,    /* devices.json */
	SRC_SONGS,      /* piano songs.json */
	SRC_DIET,       /* diet.json: today's and the next catering day's meals */
	SRC_FORECAST,   /* Open-Meteo hourly + daily forecast (every 30 min) */
	SRC_ALERTS,     /* notifications.json: what Pandora flagged (Tab5 camera, battery, updates, Pi trouble) */
	SRC_YEAR,       /* year.json: the year in review, open in December and January */
	SRC_REMINDERS,  /* reminders.json: Pandora's reminders with a time (reminder.c) */
	SRC_PANDORA,    /* messages.json: the newest messages Pandora sent (pandora.c) */
	SRC_NET,        /* Glances network: byte counters per interface, for the Pi's traffic graph */
	SRC_COUNT
} homepi_src_t;

typedef struct {
	cJSON *doc[SRC_COUNT];   /* latest good copy, NULL until the first success */
	time_t ok_at[SRC_COUNT]; /* when it last came in */
	bool failed[SRC_COUNT];  /* the last attempt failed */
	bool saved[SRC_COUNT];   /* from the SD card (offline.c): nothing came in since the start */
} homepi_docs_t;

extern const char *const HOMEPI_SRC_NAME[SRC_COUNT];

/** Fetch every source that is due. fresh[i] is a new document, NULL if not fetched; tried[i] says it was attempted. */
void homepi_fetch(cJSON *fresh[SRC_COUNT], bool tried[SRC_COUNT]);

/** Only one source, now; the same two arrays, the rest of them left empty. */
void homepi_fetch_one(homepi_src_t src, cJSON *fresh[SRC_COUNT], bool tried[SRC_COUNT]);

/** Read the reminders and Pandora's messages again now (main.c); any task. */
void homepi_poke(void);

/** Move fetched documents into docs (hold the LVGL lock: the UI reads docs). */
void homepi_merge(homepi_docs_t *docs, cJSON *fresh[SRC_COUNT], const bool tried[SRC_COUNT]);

/** Put data saved on the card where nothing came in yet; takes over saved[] (hold the LVGL lock). */
void homepi_restore(homepi_docs_t *docs, cJSON *saved[SRC_COUNT], const time_t at[SRC_COUNT]);

/** A MIDI file from homepi's song server, malloc'd (caller frees); NULL when it did not arrive whole. */
uint8_t *homepi_song(const char *file, size_t *size);

/** GET a path on homepi, starting with the port (":8100/..."): the body, malloc'd and NUL-terminated, or NULL. Any task. */
uint8_t *homepi_get(const char *path, size_t *size);

/** The same, parsed, with emoji stripped; the caller deletes it. */
cJSON *homepi_json(const char *path);

/* Small helpers for reading documents */
const char *jstr(const cJSON *obj, const char *key); /* "" when missing; numbers formatted */
double jnum(const cJSON *obj, const char *key, double fallback);
