/*
 * What the Tab5 keeps on its SD card to work without homepi: the last data of every tile and the piano songs.
 * Everything here does nothing without a card.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "homepi.h"

/* The data file; the web server must not hand it out (it has the budget) */
#define OFFLINE_DATA_NAME "last."

/** After the card is mounted: read the saved data and the list of songs. NULL and 0 where there is none;
 *  hand them to homepi_restore(). */
void offline_start(cJSON *saved[SRC_COUNT], time_t at[SRC_COUNT]);

/** Save docs when there is something new, at most every OFFLINE_SAVE_SECONDS. */
void offline_save(const homepi_docs_t *docs);

/** Make the songs on the card match homepi's list (a fresh songs.json): fetch new and changed ones, drop the rest. */
void offline_sync_songs(const cJSON *songs);

/** A song from the card, malloc'd (caller frees); NULL when it is not there. Any task. */
uint8_t *offline_song(const char *file, size_t *size);

int offline_song_count(void);
