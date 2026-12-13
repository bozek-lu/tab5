/*
 * Digital piano on the USB-A port (Yamaha EZ-310, USB MIDI): which keys are down, and practice sessions
 * recorded to the SD card: /sdcard/piano/<start>.mid (standard MIDI file) and sessions.jsonl (the list).
 * The port has 5 V only between piano_open() and piano_close(), so the dashboard costs no extra battery.
 * A session starts with the first note and ends after PIANO_IDLE_S without one, or with piano_close().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PIANO_IDLE_S    120
#define PIANO_MIN_NOTES 10 /* shorter sessions are not kept */

typedef struct {
	bool open;         /* USB port on */
	bool usb_failed;   /* the USB host did not start */
	bool connected;    /* a MIDI keyboard is ready */
	bool can_light;    /* ... and takes notes (key lights) */
	bool recording;    /* a session is running */
	bool save_failed;  /* the last save to the SD card failed */
	uint32_t seconds;  /* of the running session */
	uint32_t notes;
	uint32_t keys[4];  /* bit n = MIDI note n is down */
} piano_info_t;

typedef struct {
	int64_t start;     /* Unix time, 0 when the clock was not set */
	uint32_t seconds;
	uint32_t notes;
} piano_session_t;

/* Both return at once; the work happens in the piano task */
void piano_open(void);
void piano_close(void);
piano_info_t piano_info(void);
/* Finished sessions, newest first; returns how many were copied */
int piano_recent(piano_session_t *out, int max);
/* Seconds played today and in the last 7 days (today included), without the running session */
void piano_totals(uint32_t *today, uint32_t *week);
