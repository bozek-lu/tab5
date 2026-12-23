/*
 * Reminders from Pandora (homepi's reminders.json): a card over the whole screen and a chime when the time comes, by the
 * Tab5's own clock, so they also ring while homepi is down. Done and Snooze go back as events (events.c), which homepi
 * reads within seconds; answers are kept in NVS until homepi's file has caught up.
 */
#pragma once

#include <stdbool.h>

#include "cJSON.h"
#include "lvgl.h"

/* LVGL lock held. Every half second: show the first reminder that is due and not answered. list: reminders.json, NULL if none */
void reminder_update(const cJSON *list);
/* The card, NULL while there is none (LVGL lock held) */
lv_obj_t *reminder_card(void);
/* A card came up in the last few minutes: keep the screen on */
bool reminder_ringing(void);
