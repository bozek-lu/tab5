/*
 * Walkie-talkie with a browser on the computer or phone, relayed by homepi (raspberry-projects,
 * server/tab5/talk.py). Push to talk, one speaker at a time.
 *
 * The microphones open only between talk_press(true) and talk_press(false), which ui.c calls only for
 * a finger on the Tab5's own screen: nothing on the network can open them.
 *
 * The link to homepi (TCP :8099) exists only while it is needed: homepi asks for it (POST
 * /talk/connect) when a page opens and closes it a minute after the last one left.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

typedef struct {
	bool connected;    /* linked to homepi */
	int listeners;     /* pages open at the other end */
	bool incoming;     /* someone is talking to us */
	char who[32];      /* the last one who did */
	bool mic;          /* our microphones are on */
	int level;         /* 0-100, what they hear */
	bool off;          /* do not disturb (kept in NVS) */
	bool quiet;        /* the same while the Tab5 lies on its screen (not kept) */
	int volume;        /* 10-100 (kept in NVS) */
	char note[96];     /* a short-lived message for the panel, "" if none */
	int idle_s;        /* seconds since anyone talked */
} talk_info_t;

void talk_start(void);
/* Connect to homepi now if not connected (harmless for anyone to ask: it only ever calls homepi) */
void talk_wake(void);
/* Finger down / up on the Talk button. False when it cannot start (someone else is talking). */
bool talk_press(bool down);
talk_info_t talk_info(void);
void talk_set_volume(int volume); /* also plays a short sound at the new volume */
/* Three rising notes for a reminder; nothing while Do not disturb is on or the Tab5 lies face down */
void talk_chime(void);
void talk_set_off(bool off);
void talk_set_quiet(bool quiet); /* lying face down: also cuts off whoever is talking */
