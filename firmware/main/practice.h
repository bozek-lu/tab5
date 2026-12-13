/*
 * Piano practice: covers the dashboard. Free playing (keys, practice time, last sessions, song list) and
 * songs (falling notes; tutor.c lights the keys and waits for them). Opened from the piano tile.
 */
#pragma once

#include <stdbool.h>

/* LVGL lock held */
void practice_open(void);
/* After the screen was cleared and rebuilt (rotation): draw the practice screen again if it is open */
void practice_rebuild(void);
/* From any task */
bool practice_active(void);
