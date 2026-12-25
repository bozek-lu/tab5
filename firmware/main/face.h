/*
 * Pandora, a black cat in pixel art: ART_DOTS x ART_DOTS dots, seventeen pictures (pandora_art.h, made by
 * scripts/pandora_art.py). All of them on the screen show the same one; she blinks, looks around and moves the mouth by
 * herself. LVGL lock held for every call.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "pandora_art.h"

#define FACE_DOTS ART_DOTS

/* A square object of FACE_DOTS * dot pixels; clickable like any lv_obj (add your own event) */
lv_obj_t *face_create(lv_obj_t *parent, int dot);
/* Her picture from now on */
void face_set(art_t art);
/* Another one for a moment, then back */
void face_moment(art_t art, uint32_t ms);
/* The mouth moves for this long */
void face_talk(uint32_t ms);
/* Nobody can see the screen: no animation */
void face_freeze(bool frozen);
