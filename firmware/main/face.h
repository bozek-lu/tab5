/*
 * Pandora, a black cat in pixel art: ART_DOTS x ART_DOTS dots, ART_COUNT pictures (pandora_art.h, made by
 * scripts/pandora_art.py). Those from face_create() all show the same one; she blinks, looks around and moves the mouth by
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
/* A picture of its own that stays: beside a title, on a message. Taps go through it. */
lv_obj_t *face_small(lv_obj_t *parent, int dot, art_t art);
/* Another picture in its place */
void face_small_set(lv_obj_t *o, art_t art);
/* "rain" -> ART_RAIN, as homepi names them; ART_WAVE when unknown */
art_t face_art(const char *name);
/* Her picture from now on */
void face_set(art_t art);
/* Another one for a moment, then back */
void face_moment(art_t art, uint32_t ms);
/* The mouth moves for this long */
void face_talk(uint32_t ms);
/* Nobody can see the screen: no animation */
void face_freeze(bool frozen);
