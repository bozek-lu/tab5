/*
 * A song to practise: notes from a standard MIDI file, with a hand for each. Same rules as the iPad tutor
 * (raspberry-projects, server/piano/tutor): channels 1/2 or two note tracks are right/left hand, anything
 * else is split at middle C; notes are folded into the EZ-310's 61 keys; drums are dropped.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SONG_LOW  36 /* C2 */
#define SONG_HIGH 96 /* C7 */

enum { HAND_RIGHT, HAND_LEFT };

typedef struct {
	uint32_t t, d; /* start and length in ms */
	uint8_t note;
	uint8_t hand;
} song_note_t;

typedef struct {
	song_note_t *notes; /* by start time; PSRAM */
	int n;
	uint32_t duration;  /* ms */
} song_t;

/* false when the file is not usable; free the notes with song_free() */
bool song_parse(const uint8_t *data, size_t size, song_t *out);
void song_free(song_t *s);
