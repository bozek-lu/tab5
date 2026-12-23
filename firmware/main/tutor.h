/*
 * Song practice: lights the keys to play next on the piano (silently) and waits until they were all
 * pressed, like the iPad tutor's "Wait for me". Has its own task, so neither the screen nor the SD card
 * delays the lights. All calls return at once.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "song.h"

typedef enum {
	TUTOR_OFF,
	TUTOR_LOADING,
	TUTOR_FAILED,  /* not loaded */
	TUTOR_EMPTY,   /* the song has no notes for the chosen hand */
	TUTOR_PLAYING, /* waiting for keys */
	TUTOR_DONE,
} tutor_state_t;
typedef enum { HANDS_BOTH, HANDS_RIGHT, HANDS_LEFT } tutor_hands_t;

typedef struct {
	tutor_state_t state;
	tutor_hands_t hands;
	int step, steps;           /* chords done / in the song for the chosen hands */
	uint32_t t;                /* where the song waits, ms */
	uint32_t good, bad;
	uint64_t right, left;      /* keys to press now, bit = note - SONG_LOW */
	uint64_t struck;           /* ... of which already pressed */
	uint64_t ok, wrong;        /* keys down now that were right / wrong when pressed */
} tutor_info_t;

static inline uint64_t tutor_bit(int note)
{
	return note >= SONG_LOW && note <= SONG_HIGH ? 1ULL << (note - SONG_LOW) : 0;
}

/* Load a song from the SD card, or else from homepi's song server, and start it */
void tutor_start(const char *file);
void tutor_stop(void);
void tutor_restart(void);
void tutor_back(int steps);
void tutor_set_hands(tutor_hands_t h);
tutor_info_t tutor_info(void);
/* The loaded song. Only with the LVGL lock held: it is replaced under that lock. */
const song_t *tutor_song(void);

/* From piano.c */
void tutor_init(void);
void tutor_key(int note, bool down);   /* USB task */
void tutor_keyboard(bool connected);
void tutor_test_lights(void);
/* All lights off and the light channels' volume back to normal; waits until sent. Before the port goes off. */
void tutor_release_keyboard(void);
