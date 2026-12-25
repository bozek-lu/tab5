#define PANDORA_ART_DATA /* the pictures themselves, only here */
#include "face.h"

#include <string.h>

#include "esp_random.h"
#include "ui_kit.h"

#define N         ART_DOTS
#define MAX_FACES 4
#define MAX_SMALL 24 /* more than that are drawn too, but do not move */
#define STEP_MS   60
#define BLINK_N   4  /* steps of a blink: half, closed, closed, half */
#define PEEK_N    14 /* asleep: one look at you instead */

static lv_obj_t *s_faces[MAX_FACES];
static art_t s_mood = ART_SIT, s_moment;
static uint32_t s_moment_at, s_moment_ms, s_talk_at, s_talk_ms;
static bool s_frozen;
static char s_dots[N][N];
/* Pictures of their own (face_small): one of them at a time blinks or glances */
static struct {
	lv_obj_t *o;
	int8_t lid, look;
} s_small[MAX_SMALL];

/* ---------- the picture ---------- */

/* The same letters as in scripts/pandora_art.py */
static lv_color_t color_of(char c)
{
	switch (c) {
	case 'A': return C_ACCENT;
	case 'K': return lv_color_hex(0x171412);
	case 'S': return lv_color_hex(0x3e352f);
	case 'I': return lv_color_hex(0x6e423e);
	case 'W': return lv_color_hex(0xf3ede4);
	case 'N': return lv_color_hex(0xd87874);
	case 'E': return lv_color_hex(0xc8d64e);
	case 'D': return lv_color_hex(0x788828);
	case 'L': return lv_color_hex(0xffffff);
	case 'M': return lv_color_hex(0x8a8078);
	case 'R': return lv_color_hex(0xb04a4a);
	case 'B': return lv_color_hex(0x5ca8de);
	case 'b': return lv_color_hex(0x3468a0);
	case 'G': return lv_color_hex(0x7ec46e);
	case 'Y': return lv_color_hex(0xfad660);
	case 'O': return lv_color_hex(0xe27834);
	case 'P': return lv_color_hex(0xe296be);
	case 'T': return lv_color_hex(0x7a5438);
	case 't': return lv_color_hex(0x543826);
	case 'Z': return lv_color_hex(0x96bef0);
	case 'V': return lv_color_hex(0x3c345c);
	case 'v': return lv_color_hex(0x26223e);
	case 'C': return lv_color_hex(0xceced6);
	case 'c': return lv_color_hex(0x8c8e9a);
	case 'H': return lv_color_hex(0xe8505a);
	default: return lv_color_hex(0x171412);
	}
}

static void put(char g[N][N], int x, int y, const char *row)
{
	for (; *row; row++, x++) {
		if (x >= 0 && x < N && y >= 0 && y < N) {
			g[y][x] = *row;
		}
	}
}

/* lid: 0 open, 1 half, 2 closed; look: -1 to 1 */
static void draw_eye(char g[N][N], int x, int y, int kind, int lid, int look)
{
	if (kind == EYES_BIG) { /* 4 x 4 */
		char row[4][5] = {"EEEE", "EEEE", "EEEE", "DDDD"};
		int p = 1 + look;
		row[1][p] = row[1][p + 1] = row[2][p] = row[2][p + 1] = 'K';
		row[1][p] = 'L';
		if (lid) memcpy(row[0], "KKKK", 4), memcpy(row[1], "KKKK", 4);
		if (lid == 2) memcpy(row[2], "MKKM", 4), memcpy(row[3], "KMMK", 4);
		for (int i = 0; i < 4; i++) {
			put(g, x, y + i, row[i]);
		}
		return;
	}
	if (kind == EYES_NAP) { /* asleep: lid counts the other way, 1 or 2 is a peek */
		put(g, x, y, "EKE");
		put(g, x, y + 1, lid ? "DKD" : "KEK");
		return;
	}
	if (lid == 2 && kind != EYES_HAPPY) {
		put(g, x, y, "KKK");
		put(g, x, y + 1, "MKM");
		put(g, x, y + 2, "KMK");
		return;
	}
	if (kind == EYES_OPEN || kind == EYES_HALF) {
		char open[4] = "EEE", low[4] = "DDD";
		open[1 + look] = low[1 + look] = 'K';
		put(g, x, y, kind == EYES_HALF || lid ? "KKK" : open);
		put(g, x, y + 1, lid && kind == EYES_HALF ? "KKK" : open);
		put(g, x, y + 2, low);
	} /* happy, angry, hearts: as in the picture */
}

static void compose(char g[N][N], art_t art, int lid, int look, bool talk)
{
	for (int y = 0; y < N; y++) {
		memcpy(g[y], ART[art].dots[y], N);
	}
	int kind = ART[art].eyes, x = ART[art].eyes_x, y = ART[art].eyes_y;
	draw_eye(g, x, y, kind, lid, look);
	draw_eye(g, x + (kind == EYES_BIG ? 8 : kind == EYES_NAP ? 5 : 7), y, kind, lid, look);
	int mouth = ART[art].mouth;
	if (talk && mouth != MOUTH_NONE) { /* open and closed in turns */
		x = ART[art].mouth_x, y = ART[art].mouth_y;
		put(g, x, y, mouth == MOUTH_O ? "MKMMKM" : "KKRRKK");
		put(g, x, y + 1, mouth == MOUTH_O ? "KMKKMK" : "KKRRKK");
	}
}

/* ---------- drawing ---------- */

/* Dots of one colour next to each other are one rectangle; only the rows and dots being redrawn */
static void draw_dots(lv_event_t *e, char dots[N][N])
{
	lv_layer_t *layer = lv_event_get_layer(e);
	const lv_area_t *clip = &layer->_clip_area;
	lv_area_t a;
	lv_obj_get_coords(lv_event_get_target_obj(e), &a);
	int d = lv_area_get_width(&a) / N;
	lv_draw_rect_dsc_t r;
	lv_draw_rect_dsc_init(&r);
	for (int y = 0; y < N; y++) {
		for (int x = 0, end; x < N; x = end) {
			char c = dots[y][x];
			for (end = x + 1; end < N && dots[y][end] == c; end++) {
			}
			lv_area_t area = {a.x1 + x * d, a.y1 + y * d, a.x1 + end * d - 1, a.y1 + (y + 1) * d - 1};
			if (c != '.' && c && area.x1 <= clip->x2 && area.x2 >= clip->x1 && area.y1 <= clip->y2 && area.y2 >= clip->y1) {
				r.bg_color = color_of(c);
				lv_draw_rect(layer, &r, &area);
			}
		}
	}
}

static void draw(lv_event_t *e)
{
	draw_dots(e, s_dots);
}

static void draw_small(lv_event_t *e)
{
	static char g[N][N]; /* drawing holds the LVGL lock */
	lv_obj_t *o = lv_event_get_target_obj(e);
	int lid = 0, look = 0;
	for (int i = 0; i < MAX_SMALL; i++) {
		if (s_small[i].o == o) {
			lid = s_small[i].lid;
			look = s_small[i].look;
		}
	}
	compose(g, (art_t)(intptr_t)lv_obj_get_user_data(o), lid, look, false);
	draw_dots(e, g);
}

/* Show new dots: redraws only the part that changed (a blink is one strip, not the whole face) */
static void show(char g[N][N])
{
	int x1 = N, y1 = N, x2 = -1, y2 = -1;
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			if (g[y][x] != s_dots[y][x]) {
				x1 = LV_MIN(x1, x);
				x2 = LV_MAX(x2, x);
				y1 = LV_MIN(y1, y);
				y2 = LV_MAX(y2, y);
			}
		}
	}
	if (x2 < 0) {
		return;
	}
	memcpy(s_dots, g, sizeof s_dots);
	for (int i = 0; i < MAX_FACES; i++) {
		if (s_faces[i]) {
			lv_area_t a;
			lv_obj_get_coords(s_faces[i], &a);
			int d = lv_area_get_width(&a) / N;
			lv_area_t part = {a.x1 + x1 * d, a.y1 + y1 * d, a.x1 + (x2 + 1) * d - 1, a.y1 + (y2 + 1) * d - 1};
			lv_obj_invalidate_area(s_faces[i], &part);
		}
	}
}

/* ---------- animation ---------- */

static uint32_t between(uint32_t from, uint32_t to)
{
	return from + esp_random() % (to - from);
}

static bool talking(void)
{
	return s_talk_ms && lv_tick_elaps(s_talk_at) < s_talk_ms;
}

static void small_eyes(int i, int lid, int look)
{
	if (s_small[i].lid == lid && s_small[i].look == look) {
		return;
	}
	s_small[i].lid = lid;
	s_small[i].look = look;
	lv_area_t a;
	lv_obj_get_coords(s_small[i].o, &a);
	int d = lv_area_get_width(&a) / N, y = ART[(intptr_t)lv_obj_get_user_data(s_small[i].o)].eyes_y;
	a.y2 = a.y1 + (y + 4) * d - 1;
	a.y1 += y * d;
	lv_obj_invalidate_area(s_small[i].o, &a);
}

static void step_small(void)
{
	static uint32_t at, wait = 2000;
	static int who = -1, blink;
	if (who >= 0 && !s_small[who].o) {
		who = -1; /* its screen was closed */
	}
	if (who >= 0) {
		static const int8_t LID[BLINK_N] = {1, 2, 2, 1};
		bool nap = ART[(intptr_t)lv_obj_get_user_data(s_small[who].o)].eyes == EYES_NAP;
		bool more = blink < (nap ? PEEK_N : BLINK_N);
		small_eyes(who, !more ? 0 : nap ? 1 : LID[blink], s_small[who].look);
		blink++;
		if (!more) {
			who = -1;
			at = lv_tick_get();
			wait = between(700, 3000);
		}
		return;
	}
	if (lv_tick_elaps(at) < wait) {
		return;
	}
	at = lv_tick_get();
	int i = between(0, MAX_SMALL);
	for (int n = 0; n < MAX_SMALL; n++, i = (i + 1) % MAX_SMALL) {
		if (s_small[i].o && lv_obj_is_visible(s_small[i].o)) {
			if (between(0, 3) == 0) {
				small_eyes(i, 0, s_small[i].look ? 0 : between(0, 2) ? 1 : -1);
			} else {
				who = i;
				blink = 0;
			}
			return;
		}
	}
}

static void step(lv_timer_t *t)
{
	if (!s_frozen) {
		step_small();
	}
	static uint32_t blink_at, blink_wait = 3000, look_at, look_wait = 5000, mouth_at;
	static int blink = -1, look;
	static bool mouth;
	bool any = false;
	for (int i = 0; i < MAX_FACES; i++) {
		any |= s_faces[i] != NULL;
	}
	if (!any || s_frozen) {
		return;
	}

	if (s_moment_ms && lv_tick_elaps(s_moment_at) >= s_moment_ms) {
		s_moment_ms = 0;
	}
	art_t art = s_moment_ms ? s_moment : s_mood;
	bool nap = ART[art].eyes == EYES_NAP;

	static const int8_t LID[BLINK_N] = {1, 2, 2, 1};
	int lid = 0;
	if (blink < 0 && lv_tick_elaps(blink_at) >= blink_wait) {
		blink = 0;
	}
	if (blink >= 0) {
		lid = nap ? 1 : LID[LV_MIN(blink, BLINK_N - 1)];
		if (++blink >= (nap ? PEEK_N : BLINK_N)) {
			blink = -1;
			blink_at = lv_tick_get();
			blink_wait = nap ? between(20000, 60000) : between(0, 6) == 0 ? 180 : between(2500, 8000); /* sometimes twice */
		}
	}
	if (lv_tick_elaps(look_at) >= look_wait) {
		look_at = lv_tick_get();
		bool ahead = between(0, 5) < 2;
		look_wait = ahead ? between(3000, 9000) : between(1000, 3000);
		look = ahead ? 0 : between(0, 2) ? 1 : -1;
	}
	if (!talking()) {
		mouth = false;
	} else if (lv_tick_elaps(mouth_at) >= 170) {
		mouth_at = lv_tick_get();
		mouth = !mouth;
	}

	static char g[N][N];
	compose(g, art, lid, look, mouth);
	show(g);
}

/* ---------- */

static void gone(lv_event_t *e)
{
	for (int i = 0; i < MAX_FACES; i++) {
		if (s_faces[i] == lv_event_get_target_obj(e)) {
			s_faces[i] = NULL;
		}
	}
}

static void small_gone(lv_event_t *e)
{
	for (int i = 0; i < MAX_SMALL; i++) {
		if (s_small[i].o == lv_event_get_target_obj(e)) {
			s_small[i].o = NULL;
		}
	}
}

static lv_obj_t *square(lv_obj_t *parent, int dot)
{
	static lv_timer_t *timer;
	if (!timer) {
		timer = lv_timer_create(step, STEP_MS, NULL);
		compose(s_dots, s_mood, 0, 0, false);
	}
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, N * dot, N * dot);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	return o;
}

lv_obj_t *face_small(lv_obj_t *parent, int dot, art_t art)
{
	lv_obj_t *o = square(parent, dot);
	passive(o);
	lv_obj_set_user_data(o, (void *)(intptr_t)art);
	lv_obj_add_event_cb(o, draw_small, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(o, small_gone, LV_EVENT_DELETE, NULL);
	for (int i = 0; i < MAX_SMALL; i++) {
		if (!s_small[i].o) {
			s_small[i].o = o;
			s_small[i].lid = s_small[i].look = 0;
			break;
		}
	}
	return o;
}

void face_small_set(lv_obj_t *o, art_t art)
{
	if (o && lv_obj_get_user_data(o) != (void *)(intptr_t)art) {
		lv_obj_set_user_data(o, (void *)(intptr_t)art);
		lv_obj_invalidate(o);
	}
}

art_t face_art(const char *name)
{
	for (int i = 0; i < ART_COUNT; i++) {
		if (strcmp(name, ART_NAME[i]) == 0) {
			return i;
		}
	}
	return ART_WAVE;
}

lv_obj_t *face_create(lv_obj_t *parent, int dot)
{
	lv_obj_t *o = square(parent, dot);
	lv_obj_add_event_cb(o, draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(o, gone, LV_EVENT_DELETE, NULL);
	for (int i = 0; i < MAX_FACES; i++) {
		if (!s_faces[i]) {
			s_faces[i] = o;
			break;
		}
	}
	return o;
}

void face_set(art_t art)
{
	s_mood = art;
}

void face_moment(art_t art, uint32_t ms)
{
	s_moment = art;
	s_moment_ms = ms;
	s_moment_at = lv_tick_get();
}

void face_talk(uint32_t ms)
{
	s_talk_at = lv_tick_get();
	s_talk_ms = ms;
}

void face_freeze(bool frozen)
{
	s_frozen = frozen;
}
