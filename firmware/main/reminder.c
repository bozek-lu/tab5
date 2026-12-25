#include "reminder.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "events.h"
#include "fonts.h"
#include "nvs.h"
#include "talk.h"
#include "face.h"
#include "ui_kit.h"

static const char *TAG = "reminder";

#define KEPT         16
#define CLOCK_SET    1700000000        /* any earlier time means NTP has not answered yet */
#define CHIME_MS     60000             /* again every minute ... */
#define RING_MS      (5 * 60 * 1000)   /* ... for five minutes; the card stays until someone answers */
#define NEW_CARD_MS  700               /* a finger already on its way to something else must not answer it */

/* What was answered here. homepi's file still lists the reminder until it has read the event, with the same time; a
 * snooze gives it a new time there, so it no longer matches and rings from the file again. */
typedef struct {
	char id[12];
	int64_t at;
	int64_t again; /* snoozed until, 0 = done */
} answer_t;

static answer_t s_answers[KEPT];
static int s_next;
static bool s_loaded;

static lv_obj_t *s_card;
static answer_t s_shown;
static uint32_t s_shown_at, s_chimed_at;
static int s_waiting;
static lv_obj_t *s_more;

static void answers_load(void)
{
	nvs_handle_t h;
	s_loaded = true;
	if (nvs_open("remind", NVS_READONLY, &h) != ESP_OK) {
		return;
	}
	size_t len = sizeof s_answers;
	uint8_t next = 0;
	if (nvs_get_blob(h, "answers", s_answers, &len) != ESP_OK || len != sizeof s_answers) {
		memset(s_answers, 0, sizeof s_answers);
	} else if (nvs_get_u8(h, "next", &next) == ESP_OK) {
		s_next = next % KEPT;
	}
	nvs_close(h);
}

static void answer_add(int64_t again)
{
	answer_t *a = NULL;
	for (int i = 0; i < KEPT; i++) {
		if (s_answers[i].at == s_shown.at && strcmp(s_answers[i].id, s_shown.id) == 0) {
			a = &s_answers[i]; /* snoozed before, while homepi was away */
		}
	}
	if (!a) {
		a = &s_answers[s_next];
		s_next = (s_next + 1) % KEPT;
	}
	*a = s_shown;
	a->again = again;
	nvs_handle_t h;
	if (nvs_open("remind", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_blob(h, "answers", s_answers, sizeof s_answers);
		nvs_set_u8(h, "next", s_next);
		nvs_commit(h);
		nvs_close(h);
	}
}

static bool is_due(const char *id, int64_t at, int64_t now)
{
	for (int i = 0; i < KEPT; i++) {
		if (s_answers[i].at == at && strcmp(s_answers[i].id, id) == 0) {
			return s_answers[i].again && now >= s_answers[i].again;
		}
	}
	return now >= at;
}

static void card_close(void)
{
	if (s_card) {
		lv_obj_delete(s_card);
		s_card = s_more = NULL;
	}
}

static void close_async(void *arg)
{
	card_close();
}

/* User data: minutes to snooze, 0 = done */
static void answer_cb(lv_event_t *e)
{
	if (!s_card || lv_obj_has_state(s_card, LV_STATE_DISABLED) || lv_tick_elaps(s_shown_at) < NEW_CARD_MS) {
		return;
	}
	int minutes = (int)(intptr_t)lv_event_get_user_data(e);
	lv_obj_add_state(s_card, LV_STATE_DISABLED); /* one answer, even if the finger bounces */
	answer_add(minutes ? (int64_t)time(NULL) + minutes * 60 : 0);
	if (minutes) {
		events_add("reminder_snooze", "%s %d", s_shown.id, minutes);
	} else {
		events_add("reminder_done", "%s", s_shown.id);
	}
	lv_async_call(close_async, NULL); /* not from inside its own button's event */
}

static void answer_button(lv_obj_t *parent, const char *label, int minutes)
{
	lv_obj_t *b = button(parent, font_34, label, answer_cb);
	lv_obj_remove_event_cb(b, answer_cb); /* once more, with the minutes */
	lv_obj_add_event_cb(b, answer_cb, LV_EVENT_CLICKED, (void *)(intptr_t)minutes);
	lv_obj_set_height(b, 104);
	lv_obj_set_flex_grow(b, minutes ? 2 : 3);
	lv_obj_set_style_radius(b, 18, 0);
	if (!minutes) {
		lv_obj_set_style_bg_color(b, C_ACCENT, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(b, 0), C_ON_ACCENT, 0);
	}
}

static lv_obj_t *card_label(const lv_font_t *font, lv_color_t color, const char *t)
{
	lv_obj_t *l = text(s_card, font, color, 0, 0, t);
	lv_obj_set_width(l, lv_pct(100));
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	return l;
}

/* On the top layer, which rotation and view changes leave alone; built again for each reminder, so it has the colours in use */
static void card_open(const char *words)
{
	card_close();
	s_card = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(s_card);
	lv_obj_move_to_index(s_card, 0); /* under the red camera warning */
	lv_obj_set_size(s_card, lv_pct(100), lv_pct(100));
	lv_obj_set_style_bg_color(s_card, C_BG, 0);
	lv_obj_set_style_bg_opa(s_card, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_all(s_card, 48, 0);
	lv_obj_set_style_pad_row(s_card, 24, 0);
	lv_obj_set_flex_flow(s_card, LV_FLEX_FLOW_COLUMN);
	lv_obj_add_flag(s_card, LV_OBJ_FLAG_CLICKABLE); /* swallows taps meant for the dashboard */
	lv_obj_remove_flag(s_card, LV_OBJ_FLAG_SCROLLABLE);

	static const char *const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	char head[48];
	time_t at = s_shown.at, now = time(NULL);
	struct tm a, n;
	localtime_r(&at, &a);
	localtime_r(&now, &n);
	if (a.tm_yday == n.tm_yday && a.tm_year == n.tm_year) {
		snprintf(head, sizeof head, "Reminder · %02d:%02d", a.tm_hour, a.tm_min);
	} else {
		snprintf(head, sizeof head, "Reminder · %d %s %02d:%02d", a.tm_mday, MON[a.tm_mon % 12], a.tm_hour, a.tm_min);
	}
	card_label(font_26, C_ACCENT, head);

	lv_obj_t *cat = lv_obj_create(s_card); /* in the middle, whatever the rotation */
	lv_obj_remove_style_all(cat);
	passive(cat);
	lv_obj_set_size(cat, lv_pct(100), 4 * FACE_DOTS);
	lv_obj_center(face_small(cat, 4, ART_CLOCK));

	lv_obj_t *mid = lv_obj_create(s_card);
	lv_obj_remove_style_all(mid);
	passive(mid);
	lv_obj_set_width(mid, lv_pct(100));
	lv_obj_set_flex_grow(mid, 1);
	size_t len = strlen(words);
	lv_obj_t *l = text(mid, len <= 40 ? font_80 : len <= 100 ? font_44 : font_34, C_TEXT, 0, 0, words);
	lv_obj_set_width(l, lv_pct(100));
	lv_obj_set_style_max_height(l, lv_pct(100), 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_center(l);

	s_more = card_label(font_20, C_MUTED, "");
	s_waiting = 0;

	lv_obj_t *r = lv_obj_create(s_card);
	lv_obj_remove_style_all(r);
	passive(r);
	lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(r, 20, 0);
	answer_button(r, "Done", 0);
	answer_button(r, "10 min", 10);
	answer_button(r, "1 hour", 60);
	s_shown_at = lv_tick_get();
}

void reminder_update(const cJSON *list)
{
	int64_t now = time(NULL);
	if (!s_loaded) {
		answers_load();
	}
	if (s_card && lv_obj_has_state(s_card, LV_STATE_DISABLED)) {
		return; /* answered, about to close */
	}
	const cJSON *it, *first = NULL;
	int due = 0;
	bool still = false;
	if (now > CLOCK_SET) {
		cJSON_ArrayForEach(it, cJSON_GetObjectItem(list, "items"))
		{
			const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(it, "id"));
			const cJSON *at = cJSON_GetObjectItem(it, "at");
			if (!id || strlen(id) >= sizeof s_shown.id || !cJSON_IsNumber(at) || !is_due(id, (int64_t)at->valuedouble, now)) {
				continue;
			}
			due++;
			first = first ? first : it;
			still = still || (s_card && s_shown.at == (int64_t)at->valuedouble && strcmp(s_shown.id, id) == 0);
		}
	}
	if (!due) {
		card_close(); /* answered in Telegram */
		return;
	}
	if (!still) {
		const char *words = cJSON_GetStringValue(cJSON_GetObjectItem(first, "text"));
		s_shown = (answer_t){.at = (int64_t)cJSON_GetObjectItem(first, "at")->valuedouble};
		strlcpy(s_shown.id, cJSON_GetObjectItem(first, "id")->valuestring, sizeof s_shown.id);
		card_open(words && *words ? words : "Reminder");
		ESP_LOGI(TAG, "%s rings", s_shown.id); /* not the words: /log is open to the whole network */
		s_chimed_at = lv_tick_get();
		talk_chime();
	} else if (lv_tick_elaps(s_chimed_at) >= CHIME_MS && lv_tick_elaps(s_shown_at) < RING_MS) {
		s_chimed_at = lv_tick_get();
		talk_chime();
	}
	if (due - 1 != s_waiting) {
		s_waiting = due - 1;
		if (s_waiting) {
			lv_label_set_text_fmt(s_more, "%d more waiting", s_waiting);
		} else {
			lv_label_set_text(s_more, "");
		}
	}
}

lv_obj_t *reminder_card(void)
{
	return s_card;
}

bool reminder_ringing(void)
{
	return s_card && lv_tick_elaps(s_shown_at) < RING_MS;
}
