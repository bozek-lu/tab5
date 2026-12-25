#include "pandora.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "face.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "homepi.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "nvs.h"
#include "ui_kit.h"

static const char *TAG = "pandora";

#define ROW_ART     80 /* room for the picture of a message */
#define SHORT_BYTES 230  /* a folded message in the list: this much, at most SHORT_LINES lines */
#define SHORT_LINES 3
#define FRESH_S     3600 /* older news is only in the list: she says nothing */
#define PHOTO_MAX_H 420

static const cJSON *(*s_get)(void);
static uint32_t s_seen, s_spoken; /* message ids: read in the panel, said aloud (or old at the start) */
static bool s_started;

static lv_obj_t *s_list, *s_older; /* in the panel, NULL while it is closed */
static uint32_t s_oldest;          /* the last id in the list */
static bool s_touched;

/* One message in the panel's list; owns a copy, because the document is replaced every 30 s */
typedef struct {
	uint32_t id;
	char *text;
	bool open, folds, photo;
	lv_obj_t *label, *more, *holder;
} row_t;

typedef struct {
	enum { JOB_OLDER, JOB_PHOTO } kind;
	uint32_t id;
	int w, h;
} job_t;
static QueueHandle_t s_jobs;

/* ---------- reading messages ---------- */

static const cJSON *items(void)
{
	return cJSON_GetObjectItem(s_get ? s_get() : NULL, "items");
}

static bool is_reply(const cJSON *it)
{
	return strcmp(jstr(it, "kind"), "reply") == 0;
}

/* The newest thing she said by herself */
static const cJSON *latest(void)
{
	const cJSON *it;
	cJSON_ArrayForEach(it, items())
	{
		if (!is_reply(it)) {
			return it;
		}
	}
	return NULL;
}

static void when_text(const cJSON *it, char *out, size_t size)
{
	static const char *const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	time_t at = (time_t)jnum(it, "time", 0), now = time(NULL), before = now - 86400;
	struct tm a, n, y;
	localtime_r(&at, &a);
	localtime_r(&now, &n);
	localtime_r(&before, &y);
	char day[16] = "";
	if (a.tm_yday == y.tm_yday && a.tm_year == y.tm_year) {
		strcpy(day, "yesterday ");
	} else if (a.tm_yday != n.tm_yday || a.tm_year != n.tm_year) {
		snprintf(day, sizeof day, "%d %s ", a.tm_mday, MON[a.tm_mon % 12]);
	}
	const char *source = jstr(it, "source");
	snprintf(out, size, "%s%02d:%02d%s%s", day, a.tm_hour, a.tm_min, *source ? " · " : "", source);
}

/* The balance is only in a message opened with a tap, as on the budget tile: her panels are on the screen all the time and
 * in the screenshots. Returns whether it was there. */
static bool cover_balance(char *s)
{
	char *p = strstr(s, "Saldo: ");
	if (!p) {
		return false;
	}
	p += strlen("Saldo: ");
	char *end = p + strcspn(p, "\n");
	if (end - p > 3) {
		memcpy(p, "***", 3);
		memmove(p + 3, end, strlen(end) + 1);
	}
	return true;
}

/* Emoji leave a space at the start of a line */
static void copy_lines(char *out, size_t size, const char *s)
{
	size_t n = 0;
	bool start = true;
	for (; *s && n + 1 < size; s++) {
		if (start && *s == ' ') {
			continue;
		}
		start = *s == '\n';
		out[n++] = *s;
	}
	out[n] = '\0';
}

/* At most `bytes` and `lines`, cut on a whole character with "…". Returns whether something was cut. out: bytes + 4. */
static bool shorten(char *out, const char *s, size_t bytes, int lines)
{
	size_t n = 0;
	for (; s[n] && n < bytes; n++) {
		if (s[n] == '\n' && --lines == 0) {
			break;
		}
	}
	bool cut = s[n] != '\0';
	while (cut && n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) {
		n--;
	}
	while (cut && n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\n')) {
		n--;
	}
	memcpy(out, s, n);
	strcpy(out + n, cut ? "…" : "");
	return cut;
}

bool pandora_latest(char *text, size_t size, char *when, size_t when_size)
{
	const cJSON *it = latest();
	if (!it) {
		return false;
	}
	static char whole[600];
	copy_lines(whole, sizeof whole, jstr(it, "text"));
	cover_balance(whole);
	char *to = whole; /* no empty lines */
	for (const char *from = whole; *from; from++) {
		if (*from != '\n' || (to > whole && to[-1] != '\n')) {
			*to++ = *from;
		}
	}
	*to = '\0';
	shorten(text, whole, size - 4, 8);
	if (!*text) {
		strlcpy(text, cJSON_GetObjectItem(it, "photo") ? "(a photo)" : "…", size);
	}
	when_text(it, when, when_size);
	return true;
}

int pandora_unread(void)
{
	const cJSON *it;
	int n = 0;
	cJSON_ArrayForEach(it, items())
	{
		n += !is_reply(it) && (uint32_t)jnum(it, "id", 0) > s_seen;
	}
	return n;
}

static void mark_seen(void)
{
	uint32_t last = (uint32_t)jnum(s_get(), "last", 0);
	if (!last || last == s_seen) {
		return;
	}
	s_seen = last;
	nvs_handle_t h;
	if (nvs_open("pandora", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_u32(h, "seen", s_seen);
		nvs_commit(h);
		nvs_close(h);
	}
}

/* ---------- news ---------- */

bool pandora_update(bool may_speak, bool *spoke)
{
	static uint32_t last_was;
	static size_t size_was;
	const cJSON *d = s_get();
	uint32_t last = (uint32_t)jnum(d, "last", 0);

	*spoke = false;
	if (!last) {
		return false;
	}
	if (!s_started || last < s_spoken) { /* what came while the Tab5 was off is in the list; or homepi started over */
		s_started = true;
		s_spoken = last;
	}
	const cJSON *it = latest();
	uint32_t id = (uint32_t)jnum(it, "id", 0);
	if (may_speak && id > s_spoken) {
		s_spoken = last;
		if (time(NULL) - (time_t)jnum(it, "time", 0) < FRESH_S) {
			*spoke = true;
			face_talk(1500 + LV_MIN(strlen(jstr(it, "text")) * 40, 4500));
		}
	}

	/* edits and deletions keep the last id: the length of the texts tells */
	size_t size = 0;
	cJSON_ArrayForEach(it, items())
	{
		size += strlen(jstr(it, "text")) + 1;
	}
	bool news = last != last_was || size != size_was;
	last_was = last;
	size_was = size;
	return news;
}

/* ---------- the list ---------- */

static void row_gone(lv_event_t *e)
{
	row_t *r = lv_event_get_user_data(e);
	free(r->text);
	free(r);
}

static void ask(job_t j)
{
	if (s_jobs) {
		xQueueSend(s_jobs, &j, 0);
	}
}

static void row_show(row_t *r)
{
	if (r->open || !r->folds) {
		lv_label_set_text(r->label, r->text);
	} else {
		char brief[SHORT_BYTES + 4];
		shorten(brief, r->text, SHORT_BYTES, SHORT_LINES);
		cover_balance(brief);
		lv_label_set_text(r->label, brief);
	}
	lv_obj_set_flag(r->label, LV_OBJ_FLAG_HIDDEN, !*r->text);
	if (r->more) {
		lv_label_set_text(r->more, r->open ? "less" : r->photo ? "show photo" : "more");
	}
}

static void row_clicked(lv_event_t *e)
{
	row_t *r = lv_event_get_user_data(e);
	if (!r->folds && !r->photo) {
		return;
	}
	s_touched = true;
	r->open = !r->open;
	row_show(r);
	if (!r->photo) {
		return;
	}
	lv_obj_set_flag(r->holder, LV_OBJ_FLAG_HIDDEN, !r->open);
	if (r->open && lv_obj_get_child_count(r->holder) == 0) {
		text(r->holder, font_17, C_MUTED, 0, 0, "Getting the photo…");
		ask((job_t){JOB_PHOTO, r->id, LV_MIN(lv_obj_get_content_width(s_list) - ROW_ART, 1280), PHOTO_MAX_H});
	}
}

static void row_add(const cJSON *it)
{
	const char *words = jstr(it, "text");
	row_t *r = heap_caps_calloc(1, sizeof *r, MALLOC_CAP_SPIRAM);
	size_t size = strlen(words) + 1;
	char *copy = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
	if (!r || !copy) {
		free(r);
		free(copy);
		return;
	}
	copy_lines(copy, size, words);
	char brief[SHORT_BYTES + 4], when[48], head[80];
	r->text = copy;
	r->id = s_oldest = (uint32_t)jnum(it, "id", 0);
	r->folds = shorten(brief, copy, SHORT_BYTES, SHORT_LINES);
	r->folds |= cover_balance(brief);
	r->photo = cJSON_GetObjectItem(it, "photo") != NULL;

	lv_obj_t *o = lv_obj_create(s_list);
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_ver(o, 12, 0);
	lv_obj_set_style_pad_row(o, 6, 0);
	lv_obj_set_style_border_color(o, C_LINE, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_bg_color(o, C_PANEL2, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(o, r->folds || r->photo ? LV_OPA_COVER : LV_OPA_TRANSP, LV_STATE_PRESSED);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_user_data(o, r);
	lv_obj_add_event_cb(o, row_clicked, LV_EVENT_CLICKED, r);
	lv_obj_add_event_cb(o, row_gone, LV_EVENT_DELETE, r);

	/* the same picture as the sticker in Telegram, left of the words */
	lv_obj_set_style_pad_left(o, ROW_ART, 0);
	lv_obj_set_style_min_height(o, 24 + 2 * FACE_DOTS, 0);
	lv_obj_t *art = face_small(o, 2, face_art(jstr(it, "art")));
	lv_obj_add_flag(art, LV_OBJ_FLAG_IGNORE_LAYOUT);
	lv_obj_set_pos(art, -ROW_ART, 0);

	lv_obj_t *top = lv_obj_create(o);
	lv_obj_remove_style_all(top);
	lv_obj_set_size(top, lv_pct(100), LV_SIZE_CONTENT);
	passive(top);
	const char *kind = jstr(it, "kind");
	bool remark = strcmp(kind, "remark") == 0;
	when_text(it, when, sizeof when);
	snprintf(head, sizeof head, "%s%s", when, remark ? " · only here" : is_reply(it) ? " · answer" : "");
	text(top, font_15, r->id > s_seen && !is_reply(it) ? C_ACCENT : C_MUTED, 0, 0, head);
	if (r->folds || r->photo) {
		r->more = text_right(top, font_15, C_ACCENT, 0, 0, "");
	}
	r->label = text(o, font_20, C_TEXT, 0, 0, "");
	lv_obj_set_width(r->label, lv_pct(100));
	if (r->photo) {
		r->holder = lv_obj_create(o);
		lv_obj_remove_style_all(r->holder);
		lv_obj_set_size(r->holder, lv_pct(100), LV_SIZE_CONTENT);
		passive(r->holder);
		lv_obj_add_flag(r->holder, LV_OBJ_FLAG_HIDDEN);
	}
	row_show(r);
}

static void rows_add(const cJSON *page)
{
	const cJSON *it;
	cJSON_ArrayForEach(it, cJSON_GetObjectItem(page, "items"))
	{
		row_add(it);
	}
	lv_obj_set_flag(s_older, LV_OBJ_FLAG_HIDDEN, !cJSON_IsTrue(cJSON_GetObjectItem(page, "more")));
}

static void older_clicked(lv_event_t *e)
{
	s_touched = true;
	lv_label_set_text(lv_obj_get_child(s_older, 0), "Getting older messages…");
	ask((job_t){JOB_OLDER, s_oldest, 0, 0});
}

static void list_gone(lv_event_t *e)
{
	if (lv_event_get_target_obj(e) == s_list) {
		s_list = s_older = NULL;
	}
}

art_t pandora_latest_art(void)
{
	const cJSON *it;
	cJSON_ArrayForEach(it, cJSON_GetObjectItem(s_get(), "items"))
	{
		if (!is_reply(it)) {
			return face_art(jstr(it, "art"));
		}
	}
	return ART_WAVE;
}

void pandora_panel(lv_obj_t *body, const char *mood)
{
	lv_obj_t *hero = lv_obj_create(body);
	lv_obj_remove_style_all(hero);
	lv_obj_set_size(hero, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(hero, 28, 0);
	lv_obj_set_style_pad_bottom(hero, 14, 0);
	passive(hero);
	passive(face_create(hero, 5));
	lv_obj_t *col = lv_obj_create(hero);
	lv_obj_remove_style_all(col);
	lv_obj_set_height(col, LV_SIZE_CONTENT);
	lv_obj_set_flex_grow(col, 1);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(col, 8, 0);
	passive(col);
	static char words[200];
	char when[48];
	lv_obj_t *l = text(col, font_17, C_MUTED, 0, 0, mood);
	lv_obj_set_width(l, lv_pct(100));
	if (pandora_latest(words, sizeof words, when, sizeof when)) {
		lv_obj_set_width(text(col, font_26, C_TEXT, 0, 0, words), lv_pct(100));
	}

	s_touched = false;
	s_oldest = 0;
	s_list = lv_obj_create(body);
	lv_obj_remove_style_all(s_list);
	lv_obj_set_size(s_list, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_remove_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(s_list, list_gone, LV_EVENT_DELETE, NULL);
	s_older = button(body, font_20, "Older messages", older_clicked);
	lv_obj_set_size(s_older, lv_pct(100), 64);
	lv_obj_set_style_margin_ver(s_older, 12, 0);
	const cJSON *page = s_get();
	rows_add(page);
	if (cJSON_GetArraySize(cJSON_GetObjectItem(page, "items")) == 0) {
		text(s_list, font_17, C_MUTED, 0, 0, page ? "Nothing yet: messages are kept from now on." : "homepi has not sent her messages yet.");
	}
	mark_seen();
}

bool pandora_panel_plain(void)
{
	return s_list && !s_touched;
}

/* ---------- fetching photos and older pages, in its own task ---------- */

static row_t *row_find(uint32_t id)
{
	for (uint32_t i = 0; s_list && i < lv_obj_get_child_count(s_list); i++) {
		row_t *r = lv_obj_get_user_data(lv_obj_get_child(s_list, i));
		if (r && r->id == id) {
			return r;
		}
	}
	return NULL;
}

static void photo_gone(lv_event_t *e)
{
	lv_image_dsc_t *d = lv_event_get_user_data(e);
	lv_image_cache_drop(d);
	free((void *)d->data);
	free(d);
}

/* homepi answers "<width> <height>\n" and RGB565 pixels */
static lv_image_dsc_t *photo_get(const job_t *j)
{
	char path[80];
	size_t size = 0;
	snprintf(path, sizeof path, HOMEPI_PANDORA "photo/%u?w=%d&h=%d", (unsigned)j->id, j->w, j->h);
	uint8_t *buf = homepi_get(path, &size);
	int w = 0, h = 0, skip = 0;
	if (!buf || sscanf((char *)buf, "%d %d%n", &w, &h, &skip) != 2 || w <= 0 || h <= 0 || w > j->w || h > j->h ||
	    size != (size_t)skip + 1 + (size_t)w * h * 2) {
		free(buf);
		return NULL;
	}
	lv_image_dsc_t *d = heap_caps_calloc(1, sizeof *d, MALLOC_CAP_SPIRAM);
	if (!d) {
		free(buf);
		return NULL;
	}
	memmove(buf, buf + skip + 1, (size_t)w * h * 2); /* pixels from the aligned start */
	d->header.magic = LV_IMAGE_HEADER_MAGIC;
	d->header.cf = LV_COLOR_FORMAT_RGB565;
	d->header.w = w;
	d->header.h = h;
	d->header.stride = w * 2;
	d->data_size = (uint32_t)w * h * 2;
	d->data = buf;
	return d;
}

static void photo_put(const job_t *j, lv_image_dsc_t *d)
{
	row_t *r = row_find(j->id);
	if (!r) { /* closed meanwhile */
		if (d) {
			free((void *)d->data);
			free(d);
		}
		return;
	}
	lv_obj_clean(r->holder);
	if (!d) {
		text(r->holder, font_17, C_MUTED, 0, 0, "homepi does not have this photo any more, or did not answer.");
		return;
	}
	lv_obj_t *img = lv_image_create(r->holder);
	lv_image_set_src(img, d);
	lv_obj_add_event_cb(img, photo_gone, LV_EVENT_DELETE, d);
	passive(img);
}

static void fetch_task(void *arg)
{
	job_t j;
	while (true) {
		if (!xQueueReceive(s_jobs, &j, portMAX_DELAY)) {
			continue;
		}
		if (j.kind == JOB_PHOTO) {
			lv_image_dsc_t *d = photo_get(&j);
			bsp_display_lock(0);
			photo_put(&j, d);
			bsp_display_unlock();
		} else {
			char path[64];
			snprintf(path, sizeof path, HOMEPI_PANDORA "messages.json?before=%u", (unsigned)j.id);
			cJSON *page = homepi_json(path);
			bsp_display_lock(0);
			if (s_list && s_oldest == j.id) { /* not for a list that was opened again */
				if (page) {
					rows_add(page);
				}
				lv_label_set_text(lv_obj_get_child(s_older, 0), page ? "Older messages" : "No answer from homepi. Try again");
			}
			bsp_display_unlock();
			cJSON_Delete(page);
		}
	}
}

void pandora_init(const cJSON *(*messages)(void))
{
	s_get = messages;
	nvs_handle_t h;
	if (nvs_open("pandora", NVS_READONLY, &h) == ESP_OK) {
		nvs_get_u32(h, "seen", &s_seen);
		nvs_close(h);
	}
	s_jobs = xQueueCreate(4, sizeof(job_t));
	/* its stack is in PSRAM: it must not write to flash */
	if (!s_jobs || xTaskCreatePinnedToCoreWithCaps(fetch_task, "pandora", 8192, NULL, 3, NULL, tskNO_AFFINITY,
	                                               MALLOC_CAP_SPIRAM) != pdPASS) {
		ESP_LOGE(TAG, "no memory for the fetching task");
	}
}
