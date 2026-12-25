/*
 * What Pandora sends (homepi's outbox.py, :8100/messages.json): the list in her details panel with whole texts, photos and
 * older pages, the newest thing she said for her panels in the views, and how many are unread. Her face is face.c.
 * homepi hands the messages only to the Tab5: they have the balance and receipts. Never log their words (/log is open).
 * LVGL lock held for every call.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "face.h"
#include "lvgl.h"

/* messages: the newest document (SRC_PANDORA) or NULL */
void pandora_init(const cJSON *(*messages)(void));
/* Twice a second. may_speak: nothing covers the dashboard; spoke: she said something just now (her mouth moves).
 * True when messages came or changed since the last call. */
bool pandora_update(bool may_speak, bool *spoke);
/* Messages since her panel was last open, without answers to what was asked in Telegram */
int pandora_unread(void);
/* The last thing she said by herself, cut to size, and when ("18:42", "yesterday 18:42 · Diun"). False when there is none. */
bool pandora_latest(char *text, size_t size, char *when, size_t when_size);
/* Its picture: homepi picks it, the same as the sticker in Telegram */
art_t pandora_latest_art(void);
/* Fill her panel: face, mood line, messages. Marks them as read. */
void pandora_panel(lv_obj_t *body, const char *mood);
/* The panel is as it was opened: nothing unfolded, no older pages */
bool pandora_panel_plain(void);
