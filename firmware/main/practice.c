#include "practice.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "fonts.h"
#include "piano.h"
#include "tutor.h"
#include "ui.h"
#include "face.h"
#include "ui_kit.h"

#define WHITE_KEYS 36
#define KEYS       (SONG_HIGH - SONG_LOW + 1)
#define MAX_RECENT 12
#define MAX_SONGS  100
#define POLL_MS    10
#define ROLL_MS    3500 /* how much of the song is visible above the keys */
#define BACK_STEPS 8
#define AWAY_US    (15LL * 60 * 1000000) /* back to the dashboard after this long without a note or a tap */

#define C_RIGHT lv_color_hex(0x4cc2ff) /* blue, apart from the left hand's orange */
#define C_LEFT  lv_color_hex(0xff9f43)

typedef enum { KEY_UP, KEY_DOWN, KEY_RIGHT, KEY_LEFT, KEY_OK, KEY_WRONG } key_look_t;

typedef struct {
	char file[160], title[96];
} entry_t;

static volatile bool s_open;
static bool s_song_view, s_show_sessions;
static bool s_close, s_rebuild; /* asked for by a button, done by the timer: a button cannot delete its own screen */
static char s_title[96];
static entry_t *s_songs;
static int s_n_songs;
static lv_timer_t *s_timer;
static int64_t s_active_at;

/* Widgets of the current view; NULL when it does not have them */
static struct {
	lv_obj_t *root, *dot, *keys;
	/* free playing */
	lv_obj_t *status, *lights, *notes, *hint, *time, *count, *today, *week, *saved;
	lv_obj_t *recent_when[MAX_RECENT], *recent_what[MAX_RECENT];
	int n_recent;
	/* song */
	lv_obj_t *roll, *prompt, *score, *progress, *hand[3], *result, *result_big, *result_text;
} w;

static piano_info_t s_shown;  /* what the widgets show now */
static tutor_info_t s_tutor;
static uint8_t s_look[KEYS];
static float s_pos;           /* song position at the bottom of the roll, ms; glides to s_tutor.t */
static int64_t s_glide_at;
static int s_slow;            /* polls until the next look at totals, sessions and songs */

bool practice_active(void)
{
	return s_open;
}

/* ---------- helpers ---------- */

static bool is_black(int note)
{
	return (0x54A >> (note % 12)) & 1; /* C# D# F# G# A# */
}

static bool is_down(const piano_info_t *p, int note)
{
	return (p->keys[note >> 5] >> (note & 31)) & 1;
}

static void note_name(int note, char *out, size_t size)
{
	static const char *const NAMES[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	snprintf(out, size, "%s%d", NAMES[note % 12], note / 12 - 1);
}

static void duration(uint32_t s, char *out, size_t size)
{
	if (s < 60) {
		snprintf(out, size, "%lu s", (unsigned long)s);
	} else if (s < 3600) {
		snprintf(out, size, "%lu min", (unsigned long)(s / 60));
	} else {
		snprintf(out, size, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
	}
}

static void label(lv_obj_t *l, const char *t)
{
	if (strcmp(lv_label_get_text(l), t) != 0) {
		lv_label_set_text(l, t); /* redraws, so only when it changed */
	}
}

static void show(lv_obj_t *o, bool visible)
{
	if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) == visible) {
		visible ? lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
	}
}

/* ---------- keyboard ---------- */

static key_look_t look_of(const piano_info_t *p, int note)
{
	bool down = is_down(p, note);
	if (!s_song_view) {
		return down ? KEY_DOWN : KEY_UP;
	}
	uint64_t bit = tutor_bit(note);
	if (s_tutor.wrong & bit) return KEY_WRONG;
	if ((s_tutor.struck | s_tutor.ok) & bit) return KEY_OK;
	if (s_tutor.right & bit) return KEY_RIGHT;
	if (s_tutor.left & bit) return KEY_LEFT;
	return down ? KEY_DOWN : KEY_UP;
}

static lv_color_t key_color(int note)
{
	switch (s_look[note - SONG_LOW]) {
	case KEY_DOWN:
	case KEY_RIGHT: return C_RIGHT;
	case KEY_LEFT: return C_LEFT;
	case KEY_OK: return C_OK;
	case KEY_WRONG: return C_BAD;
	default: return is_black(note) ? lv_color_hex(0x1a1d24) : lv_color_hex(0xf2f4f8);
	}
}

/* Where a key is on the screen */
static lv_area_t key_area(int note)
{
	static const uint8_t WHITES_BEFORE[] = {0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6};
	lv_area_t k;
	lv_obj_get_coords(w.keys, &k);
	int width = lv_area_get_width(&k), height = lv_area_get_height(&k);
	int white = (note / 12 - SONG_LOW / 12) * 7 + WHITES_BEFORE[note % 12];
	int x = k.x1 + white * width / WHITE_KEYS;
	if (is_black(note)) {
		int bw = width * 6 / (WHITE_KEYS * 10);
		return (lv_area_t){x - bw / 2, k.y1, x - bw / 2 + bw - 1, k.y1 + height * 62 / 100};
	}
	return (lv_area_t){x + 1, k.y1, k.x1 + (white + 1) * width / WHITE_KEYS - 2, k.y2};
}

static bool touches(const lv_area_t *a, const lv_area_t *b)
{
	return a->x2 >= b->x1 && a->x1 <= b->x2 && a->y2 >= b->y1 && a->y1 <= b->y2;
}

static void draw_box(lv_layer_t *layer, const lv_area_t *a, lv_color_t c, int radius)
{
	lv_draw_rect_dsc_t d;
	lv_draw_rect_dsc_init(&d);
	d.bg_color = c;
	d.radius = radius;
	lv_draw_rect(layer, &d, a);
}

/* 61 objects would take about 30 KB of the scarce internal memory, so the keys are only drawn */
static void draw_keys(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	for (int pass = 0; pass < 2; pass++) { /* black keys last: they lie on top */
		for (int n = SONG_LOW; n <= SONG_HIGH; n++) {
			lv_area_t a = key_area(n);
			if (is_black(n) != (pass == 1) || !touches(&a, &layer->_clip_area)) {
				continue;
			}
			draw_box(layer, &a, key_color(n), is_black(n) ? 3 : 4);
			if (n % 12 == 0 && lv_area_get_width(&a) >= 26) {
				char name[8];
				note_name(n, name, sizeof name);
				lv_draw_label_dsc_t t;
				lv_draw_label_dsc_init(&t);
				t.font = font_14;
				t.color = lv_color_hex(0x5a6273);
				t.align = LV_TEXT_ALIGN_CENTER;
				t.text = name;
				t.text_local = 1; /* name is gone when the label is drawn: keep a copy */
				lv_area_t ta = {a.x1, a.y2 - 24, a.x2, a.y2 - 6};
				lv_draw_label(layer, &t, &ta);
			}
		}
	}
}

static void update_looks(const piano_info_t *p)
{
	for (int n = SONG_LOW; n <= SONG_HIGH; n++) {
		uint8_t look = look_of(p, n);
		if (look != s_look[n - SONG_LOW]) {
			s_look[n - SONG_LOW] = look;
			lv_area_t a = key_area(n);
			lv_obj_invalidate_area(w.keys, &a);
		}
	}
}

/* ---------- falling notes ---------- */

static void draw_roll(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t r;
	lv_obj_get_coords(w.roll, &r);
	int height = lv_area_get_height(&r);
	for (int n = SONG_LOW + 12; n <= SONG_HIGH; n += 12) { /* a line left of every C */
		lv_area_t k = key_area(n), line = {k.x1 - 1, r.y1, k.x1 - 1, r.y2};
		draw_box(layer, &line, C_PANEL2, 0);
	}
	const song_t *s = tutor_song();
	if (s_tutor.state != TUTOR_PLAYING && s_tutor.state != TUTOR_DONE) {
		return;
	}
	for (int i = 0; i < s->n; i++) {
		const song_note_t *x = &s->notes[i];
		float from = x->t - s_pos, to = from + x->d;
		if (from > ROLL_MS) {
			break;
		}
		if (to <= 0) {
			continue;
		}
		lv_area_t k = key_area(x->note);
		lv_area_t a = {k.x1 + 1, r.y2 - (int)(to * height / ROLL_MS) + 2, k.x2 - 1, r.y2 - (int)(from * height / ROLL_MS)};
		a.y1 = LV_MIN(a.y1, a.y2 - 6);
		if (!touches(&a, &layer->_clip_area)) {
			continue;
		}
		bool mine = s_tutor.hands == HANDS_BOTH || (s_tutor.hands == HANDS_RIGHT) == (x->hand == HAND_RIGHT);
		bool now = mine && x->t >= s_tutor.t && ((s_tutor.right | s_tutor.left) & tutor_bit(x->note)) && x->t < s_tutor.t + 60;
		lv_color_t c = x->hand == HAND_RIGHT ? C_RIGHT : C_LEFT;
		draw_box(layer, &a, now ? c : mine ? lv_color_mix(c, C_BG, 130) : C_LINE, 5);
	}
}

/* The roll glides to where the song waits; true while it moves */
static bool glide(void)
{
	int64_t now = esp_timer_get_time();
	float dt = (now - s_glide_at) / 1000.0f, diff = s_tutor.t - s_pos;
	s_glide_at = now;
	if (diff == 0) {
		return false;
	}
	s_pos = fabsf(diff) < 8 || fabsf(diff) > 2 * ROLL_MS ? s_tutor.t : s_pos + diff * (1 - expf(-dt / 70));
	return true;
}

/* ---------- updates: free playing ---------- */

static void update_notes(const piano_info_t *p)
{
	char names[64] = "";
	for (int n = 0; n < 128; n++) {
		if (is_down(p, n) && strlen(names) < sizeof names - 8) {
			char one[8];
			note_name(n, one, sizeof one);
			snprintf(names + strlen(names), sizeof names - strlen(names), "%s%s", names[0] ? "  " : "", one);
		}
	}
	if (names[0]) { /* the last notes stay readable after the keys are released */
		label(w.notes, names);
	}
	lv_obj_set_style_text_color(w.notes, names[0] ? C_TEXT : C_MUTED, 0);
}

static void update_status(const piano_info_t *p)
{
	lv_obj_set_style_bg_color(w.dot, p->usb_failed ? C_BAD : p->connected ? C_OK : C_WARN, 0);
	if (!w.status) {
		return;
	}
	label(w.status, p->usb_failed ? "USB did not start" : p->connected ? "Piano connected" : "Waiting for the piano");
	label(w.hint, p->usb_failed  ? "The USB port did not start. Restart the Tab5 and try again."
	              : p->connected ? "Play something, or choose a song. Recording starts with the first note."
	                             : "Connect the piano's USB TO HOST port to the USB-A port here, and switch the piano on.");
	show(w.lights, p->can_light);
	lv_obj_update_layout(w.status);
	lv_obj_align_to(w.dot, w.status, LV_ALIGN_OUT_LEFT_MID, -10, 0);
}

static void update_session(const piano_info_t *p)
{
	char buf[48];
	duration(p->seconds, buf, sizeof buf);
	label(w.time, p->recording ? buf : "–");
	snprintf(buf, sizeof buf, "%lu", (unsigned long)p->notes);
	label(w.count, p->recording ? buf : "–");
	label(w.saved, p->save_failed ? "Could not save to the SD card" : p->recording ? "Recording" : "");
	lv_obj_set_style_text_color(w.saved, p->save_failed ? C_BAD : C_OK, 0);
	show(w.hint, !p->recording);
	show(w.notes, p->recording);
}

static void update_history(const piano_info_t *p)
{
	uint32_t today, week;
	char buf[48];
	piano_totals(&today, &week);
	duration(today + p->seconds, buf, sizeof buf);
	label(w.today, buf);
	duration(week + p->seconds, buf, sizeof buf);
	label(w.week, buf);

	piano_session_t s[MAX_RECENT];
	int n = piano_recent(s, w.n_recent);
	for (int i = 0; i < w.n_recent; i++) {
		char when[32] = "", what[80] = "";
		if (i < n) {
			time_t t = (time_t)s[i].start;
			struct tm tm;
			localtime_r(&t, &tm);
			strftime(when, sizeof when, t ? "%d.%m  %H:%M" : "no date", &tm);
			duration(s[i].seconds, buf, sizeof buf);
			snprintf(what, sizeof what, "%s · %lu notes", buf, (unsigned long)s[i].notes);
		} else if (i == 0) {
			strlcpy(when, "None yet", sizeof when);
		}
		label(w.recent_when[i], when);
		label(w.recent_what[i], what);
	}
}

/* ---------- updates: song ---------- */

static void set_chosen(lv_obj_t *zone, bool on);

static void add_names(uint64_t keys, char *out, size_t size)
{
	for (int n = SONG_LOW; n <= SONG_HIGH; n++) {
		if (keys & tutor_bit(n)) {
			char one[8];
			note_name(n, one, sizeof one);
			snprintf(out + strlen(out), size - strlen(out), "%s%s", out[0] ? "  " : "", one);
		}
	}
}

static void update_song(const piano_info_t *p)
{
	char buf[128] = "";
	const tutor_info_t *t = &s_tutor;
	switch (t->state) {
	case TUTOR_LOADING: strlcpy(buf, "Loading the song…", sizeof buf); break;
	case TUTOR_FAILED: strlcpy(buf, "Not on the SD card, and homepi does not answer", sizeof buf); break;
	case TUTOR_EMPTY: strlcpy(buf, "This song has no notes for this hand", sizeof buf); break;
	case TUTOR_PLAYING:
		if (!p->connected) {
			strlcpy(buf, "Connect the piano to the USB-A port", sizeof buf);
		} else {
			add_names((t->right | t->left) & ~t->struck, buf, sizeof buf);
		}
		break;
	default: break;
	}
	label(w.prompt, buf);
	show(w.prompt, buf[0] != 0);
	lv_obj_align(w.prompt, LV_ALIGN_TOP_MID, 0, 14);

	uint32_t all = t->good + t->bad, pct = all ? t->good * 100 / all : 0;
	if (all) {
		snprintf(buf, sizeof buf, "%lu %%", (unsigned long)pct);
	} else {
		buf[0] = 0;
	}
	label(w.score, buf);
	lv_bar_set_value(w.progress, t->steps ? t->step * 1000 / t->steps : 0, LV_ANIM_OFF);
	for (int i = 0; i < 3; i++) {
		set_chosen(w.hand[i], t->hands == (tutor_hands_t)i);
	}
	show(w.result, t->state == TUTOR_DONE);
	if (t->state == TUTOR_DONE) {
		label(w.result_big, buf);
		snprintf(buf, sizeof buf, "%lu right, %lu wrong", (unsigned long)t->good, (unsigned long)t->bad);
		label(w.result_text, buf);
	}
}

/* ---------- buttons ---------- */

static void close_clicked(lv_event_t *e)
{
	s_close = true;
}

static void lights_clicked(lv_event_t *e)
{
	tutor_test_lights();
}

static void song_clicked(lv_event_t *e)
{
	const entry_t *s = &s_songs[(intptr_t)lv_event_get_user_data(e)];
	strlcpy(s_title, s->title, sizeof s_title);
	s_pos = 0;
	tutor_start(s->file);
	s_song_view = true;
	s_rebuild = true;
}

static void songs_clicked(lv_event_t *e) /* from a song back to the list */
{
	tutor_stop();
	s_song_view = false;
	s_rebuild = true;
}

static void tab_clicked(lv_event_t *e)
{
	s_show_sessions = (intptr_t)lv_event_get_user_data(e) != 0;
	s_rebuild = true;
}

static void hands_clicked(lv_event_t *e)
{
	tutor_set_hands((tutor_hands_t)(intptr_t)lv_event_get_user_data(e));
}

static void back_clicked(lv_event_t *e)
{
	tutor_back(BACK_STEPS);
}

static void restart_clicked(lv_event_t *e)
{
	tutor_restart();
}

/* Taps near the top edge register up to 50 px lower than aimed (two thirds of them missed buttons that ended
 * at y = 57), so a top button is a see-through zone, much taller than the button drawn in it. Zones lie
 * directly on the screen's root: LVGL does not look for children outside their parent. */
#define TOP_ZONE 88

static void zone_pressed(lv_event_t *e)
{
	lv_obj_t *face = lv_obj_get_child(lv_event_get_target_obj(e), 0);
	if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
		lv_obj_add_state(face, LV_STATE_PRESSED);
	} else {
		lv_obj_remove_state(face, LV_STATE_PRESSED);
	}
}

/* A button drawn at x, y that takes taps from y = top to bottom. Returns the zone; its child 0 is the button,
 * whose child 0 is the text. */
static lv_obj_t *zone_button(int x, int y, int width, int top, int bottom, const char *t, lv_event_cb_t clicked, int value)
{
	int left = x <= MARGIN ? 0 : x - 4; /* at the edge of the screen: all the way */
	lv_obj_t *z = lv_obj_create(w.root);
	lv_obj_remove_style_all(z);
	lv_obj_set_pos(z, left, top);
	lv_obj_set_size(z, x + width + 4 - left, bottom - top);
	lv_obj_remove_flag(z, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_t *b = button(z, font_17, t, clicked);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_pos(b, x - left, y - top);
	lv_obj_set_size(b, width, 44);
	lv_obj_add_event_cb(z, clicked, LV_EVENT_CLICKED, (void *)(intptr_t)value);
	lv_obj_add_event_cb(z, zone_pressed, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(z, zone_pressed, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(z, zone_pressed, LV_EVENT_PRESS_LOST, NULL);
	return z;
}

/* One of a few choices: filled when chosen */
static void set_chosen(lv_obj_t *zone, bool on)
{
	lv_obj_t *b = lv_obj_get_child(zone, 0);
	lv_obj_set_style_border_width(b, 0, 0);
	lv_obj_set_style_bg_color(b, on ? C_ACCENT : C_PANEL2, 0);
	lv_obj_set_style_text_color(lv_obj_get_child(b, 0), on ? C_BG : C_TEXT, 0);
}

/* ---------- layout ---------- */

static lv_obj_t *stat(lv_obj_t *parent, int x, int y, int width, const char *caption)
{
	lv_obj_t *b = box(parent, x, y, width, 84, C_PANEL, 14);
	text(b, font_15, C_MUTED, 18, 12, caption);
	return text_clip(b, font_26, C_TEXT, 18, 38, width - 36, "–");
}

static void load_song_list(void)
{
	int n;
	cJSON **songs = ui_songs(&n);
	if (!s_songs) {
		s_songs = heap_caps_calloc(MAX_SONGS, sizeof *s_songs, MALLOC_CAP_SPIRAM);
	}
	s_n_songs = s_songs ? LV_MIN(n, MAX_SONGS) : 0;
	for (int i = 0; i < s_n_songs; i++) {
		strlcpy(s_songs[i].file, jstr(songs[i], "file"), sizeof s_songs[i].file);
		strlcpy(s_songs[i].title, jstr(songs[i], "title"), sizeof s_songs[i].title);
	}
	free(songs);
}

static void build_list(int x, int y, int width, int height)
{
	lv_obj_t *p = box(w.root, x, y, width, height, C_PANEL, 14);
	set_chosen(zone_button(x + 16, y + 14, 110, y + 6, y + 70, "Songs", tab_clicked, 0), !s_show_sessions);
	set_chosen(zone_button(x + 134, y + 14, 110, y + 6, y + 70, "Sessions", tab_clicked, 1), s_show_sessions);
	if (s_show_sessions) {
		w.n_recent = LV_MIN((height - 80) / 40, MAX_RECENT);
		for (int i = 0; i < w.n_recent; i++) {
			w.recent_when[i] = text(p, font_17, C_TEXT, 20, 78 + i * 40, "");
			w.recent_what[i] = text(p, font_17, C_MUTED, 170, 78 + i * 40, "");
		}
		return;
	}
	lv_obj_t *l = box(p, 16, 72, width - 32, height - 84, C_PANEL, 0);
	lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_scroll_dir(l, LV_DIR_VER);
	for (int i = 0; i < s_n_songs; i++) {
		lv_obj_t *r = box(l, 0, i * 64, width - 32, 56, C_PANEL2, 10);
		lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_style_bg_color(r, C_LINE, LV_STATE_PRESSED);
		lv_obj_add_event_cb(r, song_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
		text_clip(r, font_17, C_TEXT, 14, 18, width - 60, s_songs[i].title);
	}
	if (s_n_songs == 0) {
		text(l, font_17, C_MUTED, 4, 8, "No songs from homepi yet");
	}
}

static void build_free(int W, int H, int keys_y)
{
	bool wide = W > H;
	lv_obj_t *hdr = box(w.root, 0, 0, W, HEADER_H, C_PANEL, 0);
	zone_button(MARGIN, 10, 100, 0, TOP_ZONE - 2, "Close", close_clicked, 0);
	text(hdr, font_22, C_TEXT, MARGIN + 120, 18, wide ? "Piano practice" : "Piano");
	w.status = text_right(hdr, font_17, C_TEXT, MARGIN, 21, "");
	w.dot = box(hdr, 0, 0, 10, 10, C_MUTED, LV_RADIUS_CIRCLE);
	w.lights = zone_button(W - MARGIN - 330, 10, 130, 0, TOP_ZONE - 2, "Test lights", lights_clicked, 0);

	int left_w = wide ? (W - 2 * MARGIN - GAP) * 3 / 5 : W - 2 * MARGIN, y = HEADER_H + GAP;
	lv_obj_t *now = box(w.root, MARGIN, y, left_w, 170, C_PANEL, 14);
	w.saved = text(now, font_17, C_OK, 24, 18, "");
	lv_obj_set_pos(face_small(now, 4, ART_PIANO), left_w - 24 - 128, 21);
	w.notes = text_clip(now, font_44, C_TEXT, 24, 66, left_w - 48 - 144, "");
	w.hint = text(now, font_22, C_MUTED, 24, 54, "");
	lv_obj_set_width(w.hint, left_w - 48 - 144);
	y += 170 + GAP;

	int sw = (left_w - GAP) / 2;
	w.time = stat(w.root, MARGIN, y, sw, "This session");
	w.count = stat(w.root, MARGIN + sw + GAP, y, sw, "Notes");
	w.today = stat(w.root, MARGIN, y + 84 + GAP, sw, "Today");
	w.week = stat(w.root, MARGIN + sw + GAP, y + 84 + GAP, sw, "Last 7 days");
	y += 2 * (84 + GAP);

	int rx = wide ? MARGIN + left_w + GAP : MARGIN, ry = wide ? HEADER_H + GAP : y;
	load_song_list();
	build_list(rx, ry, wide ? W - MARGIN - rx : left_w, keys_y - GAP - ry);
}

static void build_song(int W, int H, int keys_y)
{
	bool wide = W > H;
	/* portrait has a second row of buttons, far enough below the first for its zones */
	int bar_h = wide ? HEADER_H : 142, cy = wide ? 10 : 88, cx = wide ? 560 : MARGIN;
	int top = wide ? 0 : 78, bottom = wide ? TOP_ZONE : 154;
	lv_obj_t *hdr = box(w.root, 0, 0, W, bar_h, C_PANEL, 0);
	zone_button(MARGIN, 10, 100, 0, wide ? TOP_ZONE : 78, "Songs", songs_clicked, 0);
	text_clip(hdr, font_20, C_TEXT, MARGIN + 116, 20, (wide ? 540 : W - 130) - MARGIN - 116, s_title);
	static const char *const HANDS[] = {"Both", "Right", "Left"};
	for (int i = 0; i < 3; i++) {
		w.hand[i] = zone_button(cx + i * 90, cy, 82, top, bottom, HANDS[i], hands_clicked, i);
	}
	zone_button(cx + 296, cy, 110, top, bottom, "Go back", back_clicked, 0);
	zone_button(cx + 416, cy, 110, top, bottom, "Restart", restart_clicked, 0);
	w.score = text_right(hdr, font_22, C_TEXT, MARGIN + 22, 19, "");
	w.dot = box(hdr, W - MARGIN - 10, 27, 10, 10, C_MUTED, LV_RADIUS_CIRCLE);

	w.progress = lv_bar_create(w.root);
	lv_obj_remove_style_all(w.progress);
	lv_obj_set_pos(w.progress, 0, bar_h);
	lv_obj_set_size(w.progress, W, 6);
	lv_bar_set_range(w.progress, 0, 1000);
	lv_obj_set_style_bg_color(w.progress, C_PANEL2, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(w.progress, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(w.progress, C_OK, LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(w.progress, LV_OPA_COVER, LV_PART_INDICATOR);
	passive(w.progress);

	w.roll = box(w.root, 0, bar_h + 6, W, keys_y - bar_h - 8, C_BG, 0);
	lv_obj_add_event_cb(w.roll, draw_roll, LV_EVENT_DRAW_MAIN_END, NULL);
	w.prompt = text(w.roll, font_26, C_TEXT, 0, 0, "");
	lv_obj_set_style_bg_color(w.prompt, C_PANEL, 0);
	lv_obj_set_style_bg_opa(w.prompt, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(w.prompt, 24, 0);
	lv_obj_set_style_pad_hor(w.prompt, 24, 0);
	lv_obj_set_style_pad_ver(w.prompt, 8, 0);

	w.result = box(w.roll, 0, 0, 440, 352, C_PANEL, 18);
	lv_obj_align(face_small(w.result, 3, ART_TROPHY), LV_ALIGN_TOP_MID, 0, 20);
	lv_obj_center(w.result);
	lv_obj_align(text(w.result, font_22, C_MUTED, 0, 0, "Finished"), LV_ALIGN_TOP_MID, 0, 124);
	w.result_big = text(w.result, font_44, C_OK, 0, 0, "");
	lv_obj_align(w.result_big, LV_ALIGN_TOP_MID, 0, 160);
	w.result_text = text(w.result, font_20, C_TEXT, 0, 0, "");
	lv_obj_align(w.result_text, LV_ALIGN_TOP_MID, 0, 224);
	lv_obj_t *again = button(w.result, font_17, "Play again", restart_clicked);
	lv_obj_set_pos(again, 130, 282);
	lv_obj_set_size(again, 180, 44);
	lv_obj_set_ext_click_area(again, 24);
	lv_obj_add_flag(w.result, LV_OBJ_FLAG_HIDDEN);
}

/* ---------- putting it together ---------- */

static void update(bool all)
{
	piano_info_t p = piano_info();
	tutor_info_t t = tutor_info();
	bool keys = all || memcmp(p.keys, s_shown.keys, sizeof p.keys) != 0;
	bool conn = all || p.connected != s_shown.connected || p.can_light != s_shown.can_light || p.usb_failed != s_shown.usb_failed;
	bool tutor = all || memcmp(&t, &s_tutor, sizeof t) != 0;
	s_tutor = t;
	if (keys || (tutor && s_song_view)) {
		update_looks(&p);
		s_active_at = esp_timer_get_time();
	}
	if (conn) {
		update_status(&p);
	}
	if (s_song_view) {
		if (tutor || conn) {
			update_song(&p);
		}
		if (glide() || tutor) {
			lv_obj_invalidate(w.roll);
		}
	} else {
		if (keys) {
			update_notes(&p);
		}
		if (all || p.recording != s_shown.recording || p.seconds != s_shown.seconds || p.notes != s_shown.notes ||
		    p.save_failed != s_shown.save_failed) {
			update_session(&p);
		}
		if (all || --s_slow <= 0) {
			s_slow = 1000 / POLL_MS;
			update_history(&p);
			int n = 0;
			free(ui_songs(&n));
			s_rebuild |= LV_MIN(n, MAX_SONGS) != s_n_songs; /* the list came in (or grew) */
		}
	}
	s_shown = p;
}

static void build(void)
{
	lv_obj_t *scr = lv_screen_active();
	int W = lv_display_get_horizontal_resolution(NULL), H = lv_display_get_vertical_resolution(NULL);
	int keys_h = W > H ? (s_song_view ? 170 : 210) : 180, keys_y = H - keys_h;
	memset(&w, 0, sizeof w);
	memset(s_look, 0, sizeof s_look);
	w.root = box(scr, 0, 0, W, H, C_BG, 0);
	lv_obj_add_flag(w.root, LV_OBJ_FLAG_CLICKABLE); /* taps must not reach the dashboard below */
	w.keys = box(w.root, 0, keys_y, W, keys_h, C_BG, 0);
	lv_obj_add_event_cb(w.keys, draw_keys, LV_EVENT_DRAW_MAIN_END, NULL);
	if (s_song_view) {
		build_song(W, H, keys_y);
	} else {
		build_free(W, H, keys_y);
	}
	lv_obj_update_layout(w.root); /* key_area() needs the keyboard's place */
	s_rebuild = false;
	update(true);
}

static void poll(lv_timer_t *timer)
{
	int64_t now = esp_timer_get_time();
	if (lv_display_get_inactive_time(NULL) < 1000) {
		s_active_at = now;
	}
	if (s_close || now - s_active_at > AWAY_US) {
		s_close = s_song_view = false;
		s_open = false;
		tutor_stop();
		piano_close(); /* saves the session, switches the USB port off */
		lv_obj_delete(w.root);
		memset(&w, 0, sizeof w);
		s_timer = NULL;
		lv_timer_delete(timer);
		return;
	}
	if (s_rebuild) {
		lv_obj_t *old = w.root;
		build();
		lv_obj_move_to_index(w.root, lv_obj_get_index(old)); /* stay below an open Talk panel */
		lv_obj_delete(old);
		return;
	}
	update(false);
}

void practice_open(void)
{
	if (s_open) {
		return;
	}
	s_open = true;
	s_close = false;
	s_active_at = esp_timer_get_time();
	piano_open();
	build();
	s_timer = lv_timer_create(poll, POLL_MS, NULL);
}

void practice_rebuild(void)
{
	memset(&w, 0, sizeof w); /* the old widgets went with the cleared screen */
	if (s_open) {
		build();
	}
}
