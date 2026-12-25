#include "ui.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "bsp/m5stack_tab5.h"
#include "creds.h"
#include "config.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "stats.h"
#include "battery.h"
#include "power.h"
#include "talk.h"
#include "camera.h"
#include "face.h"
#include "fonts.h"
#include "offline.h"
#include "orient.h"
#include "pandora.h"
#include "practice.h"
#include "reminder.h"
#include "ui_kit.h"
#include "wifi.h"

static const char *TAG = "ui";

static const char *const MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                                     "July",    "August",   "September", "October", "November", "December"};
static const char *const DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

#define TILE_SONGS 2 /* on the piano tile, above its Practice button */

typedef enum {
	DET_NONE = -1,
	DET_DEVICE,
	DET_SOURCES,
	DET_WEATHER,
	DET_PI,
	DET_CLAUDE,
	DET_BUDGET,
	DET_PIANO,
	DET_PANDORA,
	DET_LOTTO,
	DET_RECEIPTS,
	DET_DEVICES,
	DET_DIET,
	DET_CAMERA,
	DET_ALERTS,
	DET_TALK,
	DET_SETTINGS,
	DET_YEAR,
	DET_GUEST,
} detail_t;

/* Four dashboards over the same data, switched with the pills at the bottom, in Settings or with POST /view */
typedef enum { VIEW_BENTO, VIEW_TERM, VIEW_WORDS, VIEW_PANDORA, VIEW_COUNT } view_t;
static const char *const VIEW_NAME[VIEW_COUNT] = {"Bento", "Term", "Words", "Pandora"};
static view_t s_view = VIEW_BENTO;
static volatile int s_view_req = -1; /* from POST /view, applied by tick() */
static volatile int s_size_req = -1; /* POST /view?size=: 1 Living room, 0 Normal */
static void view_clicked(lv_event_t *e);
static void set_view(view_t v);
static art_t weather_art(void);
static bool diet_shown(void); /* Settings: diet and meals shown */
static void rebuild(void);

static lv_display_t *s_disp;
static homepi_docs_t *s_docs;
static int s_rot = 90;            /* applied rotation */
static volatile int s_forced = -1; /* from /rotate, -1 = follow the IMU */
static detail_t s_detail = DET_NONE;
static volatile int s_scroll_req = -1;
static volatile int s_scroll_by;
static lv_obj_t *s_content, *s_overlay;
static bool s_show_balance;
static int s_brightness = -1; /* now, 0 while the backlight is off to save the battery */
static int s_lit = -1;        /* what it is when on: by day or at night */

/* Widgets of the current layout (rebuilt when the screen turns) */
static struct {
	lv_obj_t *containers_dot, *containers, *updated, *wifi_dot, *wifi, *pi_dot, *pi, *batt_dot, *batt, *cam_dot, *cam;
	lv_obj_t *clock, *date;
	lv_obj_t *weather_cat, *weather_icon, *weather_temp, *weather_sub, *hours;
	lv_obj_t *uptime, *cpu_bar, *cpu, *mem_bar, *mem, *temp_bar, *temp, *disk, *power;
	lv_obj_t *budget_title, *fin_updated, *month_out, *spend_bar, *spend_pct, *top_month, *last_month, *balance;
	lv_obj_t *song_count, *song_title[TILE_SONGS], *song_meta[TILE_SONGS];
	lv_obj_t *lotto_when, *lotto_prize, *lotto_euro, *lotto_last;
	lv_obj_t *claude, *pandora, *receipts, *devices, *alerts, *alerts_dot, *talk, *talk_dot, *meals, *meals_dot, *year;
	lv_obj_t *cat_box, *says, *says_when, *outside; /* Pandora: her box (NULL in Words), words, time and mood */
	bool says_grow;                                 /* a bigger font for short words */
	bool landscape;
} ui;

/* ======================= widget helpers ======================= */

static void set(lv_obj_t *label, const char *s)
{
	if (label) {
		lv_label_set_text(label, (s && *s) ? s : "–");
	}
}

static void open_detail(detail_t d);
static void close_detail(lv_event_t *e);

static void tile_clicked(lv_event_t *e)
{
	ESP_LOGI(TAG, "tile clicked (details %d)", (int)(intptr_t)lv_event_get_user_data(e));
	open_detail((detail_t)(intptr_t)lv_event_get_user_data(e));
}

/* A tile: clickable panel that opens a details view */
static lv_obj_t *tile(lv_obj_t *parent, int x, int y, int w, int h, detail_t detail)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_color(o, C_PANEL, 0);
	lv_obj_set_style_bg_color(o, C_PANEL2, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(o, 14, 0);
	lv_obj_set_style_border_color(o, C_LINE, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(o, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)detail);
	return o;
}

static lv_obj_t *tile_title(lv_obj_t *t, const char *s)
{
	lv_obj_t *l = text(t, font_15, C_MUTED, 20, 20, s);
	lv_obj_set_style_text_letter_space(l, 1, 0);
	return l;
}

static lv_obj_t *row(lv_obj_t *parent, int gap)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(o, gap, 0);
	passive(o);
	return o;
}

/* Rounded pill: optional coloured dot + text. Clickable when detail != DET_NONE. Returns the label. */
/* A pill (dot + label) in the look of the view: rounded panels in Bento, flat square-dotted fixed-width text in
 * Term, bare text in Words. Returns the label. */
static lv_obj_t *pill(lv_obj_t *parent, int height, lv_obj_t **dot_out, detail_t detail)
{
	bool term = s_view == VIEW_TERM, words = s_view == VIEW_WORDS;
	lv_obj_t *p = row(parent, 8);
	lv_obj_set_height(p, term ? height - 6 : height);
	lv_obj_set_style_pad_hor(p, term ? 10 : words ? 12 : 16, 0);
	lv_obj_set_style_radius(p, term ? 4 : height / 2, 0);
	lv_obj_set_style_bg_color(p, C_PANEL2, 0);
	lv_obj_set_style_bg_color(p, term ? C_PANEL2 : C_LINE, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(p, term || words ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_STATE_PRESSED);
	lv_obj_set_style_border_color(p, C_LINE, 0);
	lv_obj_set_style_border_width(p, term || words ? 0 : 1, 0);
	if (detail != DET_NONE) {
		lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(p, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)detail);
	}
	if (dot_out) {
		lv_obj_t *dot = box(p, 0, 0, term ? 10 : words ? 8 : 10, term ? 10 : words ? 8 : 10, C_MUTED,
		                    term ? 2 : LV_RADIUS_CIRCLE);
		*dot_out = dot;
	}
	const lv_font_t *f = term ? font_mono_20 : font_17;
	lv_obj_t *l = text(p, f, words ? C_MUTED : C_TEXT, 0, 0, "…");
	if (term || words) { /* one line; long texts end in "…" instead of pushing the rest off the screen */
		lv_obj_set_style_max_width(l, term ? 216 : 320, 0);
		lv_obj_set_height(l, lv_font_get_line_height(f));
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	}
	return l;
}

static void set_dot(lv_obj_t *dot, lv_color_t c)
{
	if (dot) {
		lv_obj_set_style_bg_color(dot, c, 0);
	}
}

static lv_obj_t *bar(lv_obj_t *parent, int x, int y, int w)
{
	lv_obj_t *b = lv_bar_create(parent);
	lv_obj_remove_style_all(b);
	lv_obj_set_pos(b, x, y);
	lv_obj_set_size(b, w, 8);
	lv_bar_set_range(b, 0, 100);
	lv_obj_set_style_bg_color(b, C_PANEL2, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_radius(b, 4, LV_PART_MAIN);
	lv_obj_set_style_bg_color(b, C_ACCENT, LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
	lv_obj_set_style_radius(b, 4, LV_PART_INDICATOR);
	passive(b);
	return b;
}

static lv_obj_t *stat_box(lv_obj_t *parent, int x, int y, int w, const char *caption, lv_obj_t **box_out)
{
	lv_obj_t *b = box(parent, x, y, w, 60, C_PANEL2, 10);
	text(b, font_14, C_MUTED, 12, 8, caption);
	if (box_out) {
		*box_out = b;
	}
	return text_clip(b, font_20, C_TEXT, 12, 28, w - 24, "–");
}

/* ======================= small data helpers ======================= */

static const cJSON *doc(homepi_src_t s)
{
	if (!s_docs) {
		return NULL;
	}
	if (s == SRC_DIET && s_docs->doc[s]) { /* it says "today": an older day's menu would be wrong */
		time_t now = time(NULL), at = s_docs->ok_at[s];
		struct tm a, b;
		localtime_r(&now, &a);
		localtime_r(&at, &b);
		if (a.tm_year >= 124 && b.tm_year >= 124 && now - at > 3 * REFRESH_SECONDS && a.tm_yday != b.tm_yday) {
			return NULL;
		}
	}
	return s_docs->doc[s];
}

/* Is homepi answering? Offline: what the screen shows is old, from memory or from the SD card (offline.c) */
typedef enum { PI_WAITING, PI_OK, PI_OFFLINE } pi_state_t;

static pi_state_t pi_state(void)
{
	time_t at = s_docs ? s_docs->ok_at[SRC_STATUS] : 0;
	if (at && !s_docs->saved[SRC_STATUS] && time(NULL) - at <= 3 * REFRESH_SECONDS) {
		return PI_OK;
	}
	/* no failure yet: just started, back from practice (no fetching meanwhile), or the clock was set */
	return s_docs && (s_docs->failed[SRC_STATUS] || (at && tab5_wifi_state() != WIFI_STATE_CONNECTED)) ? PI_OFFLINE : PI_WAITING;
}

const char *ui_homepi_state(void)
{
	static const char *const NAME[] = {"waiting", "ok", "offline"};
	return NAME[pi_state()];
}

/* When old data is from: "18:42", or "22 Dec" for another day (or while the clock is not set) */
static void data_age(homepi_src_t s, char *out, size_t size)
{
	static const char *const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	time_t now = time(NULL), at = s_docs->ok_at[s];
	struct tm a, b;
	localtime_r(&now, &a);
	localtime_r(&at, &b);
	out[0] = '\0';
	if (b.tm_year < 124) {
		return; /* came in before the clock was set */
	}
	if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
		snprintf(out, size, "%02d:%02d", b.tm_hour, b.tm_min);
	} else {
		snprintf(out, size, "%d %s", b.tm_mday, MON[b.tm_mon]);
	}
}

/* The Pi's own LAN traffic (eth* / en* / wl* interfaces, both ways) in bytes per second, for its details panel, from
 * the change in Glances' byte counters between two refreshes (its own *_rate_per_sec depends on when other clients
 * last asked); < 0 until two readings arrived */
static float s_pi_net = -1;

static void pi_net_update(void)
{
	static double prev;
	static int64_t prev_us;
	static time_t seen;
	const cJSON *n = doc(SRC_NET);
	if (!n || s_docs->ok_at[SRC_NET] == seen) {
		return; /* nothing new: the last fetch failed */
	}
	seen = s_docs->ok_at[SRC_NET];
	double total = 0;
	bool found = false;
	const cJSON *it;
	cJSON_ArrayForEach(it, n)
	{
		const char *name = jstr(it, "interface_name");
		if (!strncmp(name, "eth", 3) || !strncmp(name, "en", 2) || !strncmp(name, "wl", 2)) {
			total += jnum(it, "bytes_all_gauge", 0);
			found = true;
		}
	}
	if (!found) {
		return;
	}
	int64_t now = esp_timer_get_time();
	if (prev_us && total >= prev && now - prev_us > 1000000) { /* counters start again after the Pi restarts */
		s_pi_net = (float)((total - prev) * 1e6 / (double)(now - prev_us));
	}
	prev = total;
	prev_us = now;
}

/* Internet latency: homepi pings a public resolver 10 times each minute into status.json (internet_ms average,
 * internet_ms_max worst, internet_loss percent; -1 when unknown). The router's traffic counters were tried first: its
 * hardware acceleration skips them, so they missed most traffic. */
static float s_inet_ms = -1, s_inet_max = -1, s_inet_loss = -1;

static lv_color_t ms_color(float ms)
{
	return ms < 40 ? C_ACCENT : ms < 100 ? C_WARN : C_BAD;
}

static void internet_update(void)
{
	static char seen[8];
	const cJSON *s = doc(SRC_STATUS);
	if (!s || s_docs->saved[SRC_STATUS] || !strcmp(seen, jstr(s, "updated"))) {
		return; /* old data from the card, or the same minute as last time: status.json is written once a minute, fetched twice */
	}
	strlcpy(seen, jstr(s, "updated"), sizeof seen);
	s_inet_ms = (float)jnum(s, "internet_ms", -1);
	s_inet_max = (float)jnum(s, "internet_ms_max", -1);
	s_inet_loss = (float)jnum(s, "internet_loss", -1);
	if (s_inet_ms >= 0) {
		stats_internet(s_inet_ms);
	}
}

/* "840 B/s", "12.4 KB/s", "3.1 MB/s" */
static void rate_text(float bps, char *out, size_t size)
{
	if (bps < 0) snprintf(out, size, "--");
	else if (bps < 1000) snprintf(out, size, "%.0f B/s", bps);
	else if (bps < 100e3) snprintf(out, size, "%.1f KB/s", bps / 1e3);
	else if (bps < 1e6) snprintf(out, size, "%.0f KB/s", bps / 1e3);
	else snprintf(out, size, "%.1f MB/s", bps / 1e6);
}

static bool time_ok(struct tm *tm)
{
	time_t now = time(NULL);
	localtime_r(&now, tm);
	return tm->tm_year >= 124; /* NTP has set the clock */
}

/* Rounded temperature without "-0" */
static int deg(double v)
{
	long r = lround(v);
	return r == 0 ? 0 : (int)r;
}

static const char *weather_word(int code)
{
	switch (code) {
	case 0: return "bezchmurnie";
	case 1: return "prawie bezchmurnie";
	case 2: return "częściowe zachmurzenie";
	case 3: return "pochmurno";
	case 45: case 48: return "mgła";
	case 51: case 53: case 55: return "mżawka";
	case 56: case 57: return "marznąca mżawka";
	case 61: case 63: return "deszcz";
	case 65: case 82: return "ulewa";
	case 66: case 67: return "marznący deszcz";
	case 71: case 73: return "śnieg";
	case 75: return "śnieżyca";
	case 77: return "ziarna śniegu";
	case 80: case 81: return "przelotny deszcz";
	case 85: case 86: return "przelotny śnieg";
	case 95: case 96: case 99: return "burza";
	default: return "zmiennie";
	}
}

static const char *weather_symbol(const char *sky)
{
	if (strstr(sky, "burz")) return "⚡";
	if (strstr(sky, "śnie")) return "❄";
	if (strstr(sky, "deszcz") || strstr(sky, "ulew") || strstr(sky, "mżaw")) return "☂";
	if (strstr(sky, "bezchmur")) return "☀";
	if (*sky) return "☁";
	return "";
}

/* Index of the current hour in the forecast's hourly arrays, -1 if unknown */
static int forecast_now_index(const cJSON *fc)
{
	struct tm tm;
	if (!fc || !time_ok(&tm)) {
		return -1;
	}
	char key[20];
	strftime(key, sizeof key, "%Y-%m-%dT%H:00", &tm);
	const cJSON *times = cJSON_GetObjectItem(cJSON_GetObjectItem(fc, "hourly"), "time");
	int i = 0;
	const cJSON *t;
	cJSON_ArrayForEach(t, times)
	{
		if (cJSON_IsString(t) && strcmp(t->valuestring, key) == 0) {
			return i;
		}
		i++;
	}
	return -1;
}

static double arr_num(const cJSON *parent, const char *key, int i)
{
	const cJSON *v = cJSON_GetArrayItem(cJSON_GetObjectItem(parent, key), i);
	return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static const char *arr_str(const cJSON *parent, const char *key, int i)
{
	const cJSON *v = cJSON_GetArrayItem(cJSON_GetObjectItem(parent, key), i);
	return cJSON_IsString(v) ? v->valuestring : "";
}

static lv_color_t meal_color(const char *status)
{
	if (strcmp(status, "done") == 0) return C_OK;
	if (strcmp(status, "due") == 0) return C_WARN;
	if (strcmp(status, "snoozed") == 0) return C_PURPLE;
	return C_MUTED;
}

static const char *meal_status_text(const char *status)
{
	if (strcmp(status, "done") == 0) return "eaten";
	if (strcmp(status, "due") == 0) return "now";
	if (strcmp(status, "snoozed") == 0) return "snoozed";
	return "";
}

static void day_title(const cJSON *day, char *out, size_t size)
{
	const char *date = jstr(day, "date");
	bool today = cJSON_IsTrue(cJSON_GetObjectItem(day, "today"));
	double kcal = jnum(day, "kcal", 0);
	snprintf(out, size, "%s %s", today ? "Today" : "Next day", date);
	if (!cJSON_IsTrue(cJSON_GetObjectItem(day, "catering"))) {
		snprintf(out + strlen(out), size - strlen(out), " · no catering");
	} else if (kcal > 0) {
		snprintf(out + strlen(out), size - strlen(out), " · %.0f kcal", kcal);
	}
}

/* ======================= tiles ======================= */

/* Portrait header is too narrow for everything: no title or "updated", shorter pill texts, "13/13" only when something
 * stopped */
static bool s_compact_header;

static void build_header(int W)
{
	s_compact_header = W < lv_display_get_vertical_resolution(s_disp);
	bool term = s_view == VIEW_TERM, words = s_view == VIEW_WORDS;
	/* Bento: a panel; Term: a status line with an accent rule; Words: the page itself with a hairline */
	lv_obj_t *hdr = box(lv_screen_active(), 0, 0, W, HEADER_H, words ? C_BG : C_PANEL, 0);
	lv_obj_set_style_border_color(hdr, term ? C_ACCENT : C_LINE, 0);
	lv_obj_set_style_border_width(hdr, term ? 2 : 1, 0);
	lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_t *left = row(hdr, 14);
	lv_obj_align(left, LV_ALIGN_LEFT_MID, MARGIN, 0);
	/* Settings: the gear and "homepi" (only the gear in portrait, where the header is narrow) */
	lv_obj_t *st = row(left, 8);
	lv_obj_set_height(st, 44);
	lv_obj_set_style_pad_hor(st, 10, 0);
	lv_obj_set_style_radius(st, 22, 0);
	lv_obj_set_style_bg_color(st, C_PANEL2, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(st, LV_OPA_COVER, LV_STATE_PRESSED);
	lv_obj_add_flag(st, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(st, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)DET_SETTINGS);
	lv_obj_set_ext_click_area(st, 12);
	text(st, font_gear, C_MUTED, 0, 0, "⚙");
	if (term) { /* a shell prompt */
		lv_obj_t *pr = text(st, font_mono_20, C_OK, 0, 0, s_compact_header ? "~$" : "tab5@homepi:~$");
		lv_label_set_recolor(pr, true);
	} else if (!s_compact_header) {
		text(st, words ? font_20 : font_22, words ? C_MUTED : C_TEXT, 0, 0, "homepi");
	}
	ui.containers = pill(left, 40, &ui.containers_dot, DET_PI);
	ui.updated = text(left, font_15, C_MUTED, 0, 0, "");
	if (s_compact_header || term) { /* Term: the fixed-width text is wider; the pi box has the news */
		lv_obj_add_flag(ui.updated, LV_OBJ_FLAG_HIDDEN);
	}
	if (s_compact_header && term) {
		lv_obj_add_flag(lv_obj_get_parent(ui.containers), LV_OBJ_FLAG_HIDDEN);
	}
	lv_obj_t *right = row(hdr, 10);
	lv_obj_align(right, LV_ALIGN_RIGHT_MID, -MARGIN, 0);
	/* camera lock state, always shown: tap it to lock or unlock (only here, on the Tab5) */
	ui.cam = pill(right, 40, &ui.cam_dot, DET_CAMERA);
	lv_label_set_text(ui.cam, "");
	ui.batt = pill(right, 40, &ui.batt_dot, DET_DEVICE);
	ui.wifi = pill(right, 40, &ui.wifi_dot, DET_DEVICE);
	ui.pi = pill(right, 40, &ui.pi_dot, DET_SOURCES);
	/* Taps near the screen edge register 5-10 px lower than aimed: let the header pills take taps
	 * across the full header height (the rows must be that tall too, or LVGL never looks inside). */
	lv_obj_set_height(left, HEADER_H);
	lv_obj_set_height(right, HEADER_H);
	lv_obj_t *hp[] = {ui.containers, ui.cam, ui.batt, ui.wifi, ui.pi};
	for (size_t i = 0; i < 5; i++) {
		lv_obj_set_ext_click_area(lv_obj_get_parent(hp[i]), 12);
	}
}

/* Pandora with the last thing she said, in every view: her face `dot` pixels per dot; beside: the words next to it, else
 * under it. says_fill() writes, cat_tick() moves her. */
static void cat_spot(lv_obj_t *p, int x, int y, int w, int h, int dot, bool beside, const lv_font_t *font, const lv_font_t *small)
{
	int fs = FACE_DOTS * dot, tx = x + fs + 20, tw = w - fs - 20;
	lv_obj_t *f = face_create(p, dot);
	lv_obj_set_pos(f, x, y + (beside ? (h - fs) / 2 : 0));
	passive(f); /* a tap goes to the box */
	ui.says_when = text(p, small, C_MUTED, tx, y, "");
	lv_obj_set_width(ui.says_when, tw);
	int sh = lv_font_get_line_height(small), top = beside ? sh + 6 : fs + 12;
	lv_obj_set_style_max_height(ui.says_when, beside ? sh : fs / sh * sh, 0);
	lv_label_set_long_mode(ui.says_when, LV_LABEL_LONG_MODE_DOTS);
	ui.says = text(p, font, C_TEXT, beside ? tx : x, y + top, "");
	lv_obj_set_width(ui.says, beside ? tw : w);
	int lh = lv_font_get_line_height(font); /* whole lines only */
	lv_obj_set_style_max_height(ui.says, LV_MAX((h - top) / lh, 1) * lh, 0);
	lv_label_set_long_mode(ui.says, LV_LABEL_LONG_MODE_DOTS);
	ui.says_grow = false;
}

static void build_cat(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = ui.cat_box = tile(p, x, y, w, h, DET_PANDORA);
	tile_title(t, "PANDORA");
	cat_spot(t, 20, 50, w - 40, h - 50 - 14, 4, false, font_20, font_15);
}

/* Clock, date and the weather in short: tap for the forecast (the Tab5's own details are on the header pills) */
static void build_clock(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_WEATHER);
	bool narrow = w < 350;
	ui.clock = text(t, narrow ? font_clock_s : font_clock, C_TEXT, narrow ? 18 : 14, narrow ? 14 : -4, "--:--");
	ui.date = text(t, font_22, C_MUTED, 22, 150, "waiting for the time…");
	int wy = h - 124;
	ui.weather_cat = face_small(t, 2, weather_art());
	lv_obj_set_pos(ui.weather_cat, w - 80, wy - 12);
	ui.weather_icon = text(t, font_symbols, C_ACCENT, 20, wy, "");
	ui.weather_temp = text(t, font_34, C_ACCENT, 92, wy, "–");
	ui.weather_sub = text_clip(t, font_15, C_MUTED, 22, wy + 52, w - 44, "");
	ui.hours = text_clip(t, font_15, C_TEXT, 22, wy + 78, w - 44, "");
}

static void build_pi(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_PI);
	tile_title(t, "RASPBERRY PI");
	ui.uptime = text_right(t, font_14, C_MUTED, 20, 22, "");
	const char *names[] = {"CPU", "Memory", "Temp"};
	lv_obj_t **bars[] = {&ui.cpu_bar, &ui.mem_bar, &ui.temp_bar};
	lv_obj_t **vals[] = {&ui.cpu, &ui.mem, &ui.temp};
	for (int i = 0; i < 3; i++) {
		int ry = 54 + i * 32;
		text(t, font_17, C_TEXT, 20, ry, names[i]);
		*bars[i] = bar(t, 110, ry + 6, w - 110 - 90);
		*vals[i] = text_right(t, font_17, C_TEXT, 20, ry, "–");
	}
	int by = h - 44;
	lv_obj_set_pos(face_small(t, 2, ART_RASPBERRY), w - 80, h - 64 - 6);
	text(t, font_15, C_MUTED, 20, by + 2, "Free");
	ui.disk = text(t, font_17, C_TEXT, 64, by, "–");
	text(t, font_15, C_MUTED, w / 2 + 10, by + 2, "Power");
	ui.power = text(t, font_17, C_TEXT, w / 2 + 66, by, "–");
}

static void balance_clicked(lv_event_t *e)
{
	s_show_balance = !s_show_balance;
	set(ui.balance, s_show_balance ? jstr(doc(SRC_FINANCE), "balance") : "• • • • •");
}

static void build_budget(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_BUDGET);
	ui.budget_title = tile_title(t, "BUDGET");
	ui.fin_updated = text_right(t, font_14, C_MUTED, 20, 22, "");
	lv_obj_set_flag(ui.fin_updated, LV_OBJ_FLAG_HIDDEN, w < 310); /* no room next to "BUDGET · DECEMBER" */
	text(t, font_17, C_MUTED, 20, 54, "Spent this month");
	ui.month_out = text(t, font_44, C_TEXT, 20, 76, "–");
	lv_obj_set_pos(face_small(t, 2, ART_MONEY), w - 84, 62);
	ui.spend_bar = bar(t, 20, 138, w - 40);
	ui.spend_pct = text_clip(t, font_15, C_MUTED, 20, 152, w - 40, "");
	ui.top_month = text_clip(t, font_15, C_MUTED, 20, 176, w - 40, "");
	int bw = (w - 50) / 2;
	ui.last_month = stat_box(t, 20, h - 80, bw, "Last month", NULL);
	lv_obj_t *bal_box;
	ui.balance = stat_box(t, 30 + bw, h - 80, bw, "Balance · tap", &bal_box);
	lv_label_set_text(ui.balance, s_show_balance ? jstr(doc(SRC_FINANCE), "balance") : "• • • • •");
	lv_obj_add_flag(bal_box, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_style_bg_color(bal_box, C_LINE, LV_STATE_PRESSED);
	lv_obj_add_event_cb(bal_box, balance_clicked, LV_EVENT_CLICKED, NULL);
}

static void practice_clicked(lv_event_t *e)
{
	practice_open();
}

static void build_piano(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_PIANO);
	tile_title(t, "PIANO");
	ui.song_count = text_right(t, font_14, C_MUTED, 20, 22, "");
	for (int i = 0; i < TILE_SONGS; i++) {
		lv_obj_t *b = box(t, 20, 52 + i * 64, w - 40, 56, C_PANEL2, 10);
		ui.song_title[i] = text_clip(b, font_17, C_TEXT, 14, 7, w - 68, "");
		ui.song_meta[i] = text_clip(b, font_14, C_MUTED, 14, 31, w - 68, "");
	}
	int top = 52 + TILE_SONGS * 64 - 8, room = h - 76 - top;
	if (room >= 64) {
		lv_obj_set_pos(face_small(t, 2, ART_PIANO), (w - 64) / 2, top + (room - 64) / 2);
	}
	/* the one filled button on the dashboard */
	lv_obj_t *go = button(t, font_20, "Practice", practice_clicked);
	lv_obj_set_pos(go, 20, h - 76);
	lv_obj_set_size(go, w - 40, 56);
	lv_obj_set_style_bg_color(go, C_ACCENT, 0);
	lv_obj_set_style_bg_color(go, lv_color_darken(C_ACCENT, LV_OPA_20), LV_STATE_PRESSED);
	lv_obj_set_style_border_width(go, 0, 0);
	lv_obj_set_style_text_color(lv_obj_get_child(go, 0), C_ON_ACCENT, 0);
}

static void build_lotto(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_LOTTO);
	tile_title(t, "LOTTO");
	lv_obj_set_pos(face_small(t, 2, ART_LOTTO), w - 84, 18);
	ui.lotto_prize = text_clip(t, font_34, C_ACCENT, 20, 50, w - 112, "–");
	ui.lotto_when = text_clip(t, font_17, C_TEXT, 20, 98, w - 40, "");
	ui.lotto_euro = text_clip(t, font_15, C_MUTED, 20, h - 74, w - 40, "");
	ui.lotto_last = text_clip(t, font_15, C_MUTED, 20, h - 48, w - 40, "");
}

/* A line inside a tile that opens its own details. Returns the label. */
static lv_obj_t *tile_line(lv_obj_t *t, int x, int y, int w, int h, detail_t detail)
{
	lv_obj_t *b = box(t, x, y, w, h, C_PANEL2, 10);
	lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_style_bg_color(b, C_LINE, LV_STATE_PRESSED);
	lv_obj_add_event_cb(b, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)detail);
	return text_clip(b, font_17, C_TEXT, 14, (h - lv_font_get_line_height(font_17)) / 2, w - 28, "…");
}

/* Devices, Pandora and receipts: one line each, each with its own details */
static void build_home(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_DEVICES);
	tile_title(t, "HOME");
	int lh = (h - 52 - 16 - 2 * 8) / 3;
	ui.devices = tile_line(t, 20, 52, w - 40, lh, DET_DEVICES);
	ui.pandora = tile_line(t, 20, 52 + (lh + 8), w - 40, lh, DET_PANDORA);
	ui.receipts = tile_line(t, 20, 52 + 2 * (lh + 8), w - 40, lh, DET_RECEIPTS);
}

static lv_obj_t *build_pills(lv_obj_t *p, int x, int y, int w)
{
	bool term = s_view == VIEW_TERM, words = s_view == VIEW_WORDS;
	lv_obj_t *r = row(p, term ? 6 : 12);
	lv_obj_set_pos(r, x, y);
	lv_obj_set_width(r, w);
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_row(r, term ? 6 : 12, 0);
	if (term) { /* a tmux status bar along the bottom edge: full width, accent rule on top */
		lv_obj_set_width(r, w + 2 * MARGIN);
		lv_obj_set_height(r, LV_SIZE_CONTENT);
		lv_obj_align(r, LV_ALIGN_BOTTOM_LEFT, 0, 0);
		lv_obj_set_style_pad_hor(r, MARGIN - 8, 0);
		lv_obj_set_style_pad_ver(r, 8, 0);
		lv_obj_set_style_bg_color(r, C_PANEL, 0);
		lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
		lv_obj_set_style_border_color(r, C_ACCENT, 0);
		lv_obj_set_style_border_width(r, 2, 0);
		lv_obj_set_style_border_side(r, LV_BORDER_SIDE_TOP, 0);
	} else if (words) { /* centred under the text, like links at the foot of a page */
		lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	}
	/* the view switch first, so it is always on the first line; kept together */
	lv_obj_t *sw = row(r, term ? 2 : 6);
	static const char *const TERM_NAME[VIEW_COUNT] = {"0:bento", "1:term", "2:words", "3:cat"};
	for (int v = 0; v < VIEW_COUNT; v++) {
		lv_obj_t *l = pill(sw, 46, NULL, DET_NONE);
		lv_obj_t *p = lv_obj_get_parent(l);
		lv_label_set_text(l, term ? TERM_NAME[v] : VIEW_NAME[v]);
		lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(p, view_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)v);
		if (v == (int)s_view && words) { /* the current view: accent text, underlined */
			lv_obj_set_style_text_color(l, C_ACCENT, 0);
			lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_UNDERLINE, 0);
		} else if (v == (int)s_view) {
			lv_obj_set_style_bg_color(p, C_ACCENT, 0);
			lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
			lv_obj_set_style_border_color(p, C_ACCENT, 0);
			lv_obj_set_style_text_color(l, C_ON_ACCENT, 0);
		}
	}
	/* only while Pandora has flagged something in the last day */
	ui.alerts = pill(r, 46, &ui.alerts_dot, DET_ALERTS);
	lv_obj_add_flag(lv_obj_get_parent(ui.alerts), LV_OBJ_FLAG_HIDDEN);
	/* December and January, when homepi has the year in review open */
	ui.year = pill(r, 46, NULL, DET_YEAR);
	lv_obj_add_flag(lv_obj_get_parent(ui.year), LV_OBJ_FLAG_HIDDEN);
	/* the next meal; the whole menu is in its details */
	if (diet_shown()) {
		ui.meals = pill(r, 46, &ui.meals_dot, DET_DIET);
		lv_label_set_text(ui.meals, "Meals");
	}
	ui.talk = pill(r, 46, &ui.talk_dot, DET_TALK);
	lv_label_set_text(ui.talk, "Talk");
	if (!term) { /* Term has it behind the header's Wi-Fi pill, so its bar stays one line */
		lv_label_set_text(pill(r, 46, NULL, DET_GUEST), "Guest Wi-Fi");
	}
	if (term) { /* a separator after the windows, as in tmux */
		text(r, font_mono_20, C_LINE, 0, 0, "│");
	}
	if (s_view != VIEW_BENTO) { /* Bento has it on the piano tile */
		lv_obj_t *pr = pill(r, 46, NULL, DET_NONE);
		lv_label_set_text(pr, "Practice");
		lv_obj_add_flag(lv_obj_get_parent(pr), LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(lv_obj_get_parent(pr), practice_clicked, LV_EVENT_CLICKED, NULL);
	}
	if (!term) { /* Term has Claude in its home box, and the bar stays one line */
		ui.claude = pill(r, 46, NULL, DET_CLAUDE); /* lowest priority: last */
	}
	return r;
}

/* ======================= camera warning and switch ======================= */

static lv_indev_t *s_touch_indev;
static lv_obj_t *s_cam_warn, *s_cam_who;

/* The camera lock and the Talk button only obey the Tab5's own touch screen (there is no remote tapping; this guards
 * against any other input device that might be added later) */
static bool real_touch(lv_event_t *e)
{
	lv_indev_t *i = lv_event_get_indev(e);
	if (!i) {
		i = lv_indev_active();
	}
	if (s_touch_indev && i == s_touch_indev) {
		return true;
	}
	ESP_LOGW(TAG, "ignored a press that was not a touch");
	return false;
}

static void close_detail_async(void *arg)
{
	close_detail(NULL);
}

/* Camera panel buttons: user data 1 = lock, 0 = unlock, 2 = keep as it is (just close) */
static void cam_choice_cb(lv_event_t *e)
{
	int choice = (int)(intptr_t)lv_event_get_user_data(e);
	if (choice != 2) {
		if (!real_touch(e)) {
			return;
		}
		camera_set_blocked(choice == 1);
	}
	lv_async_call(close_detail_async, NULL); /* not from inside the panel's own event */
}

static void open_detail_async(void *arg)
{
	open_detail((detail_t)(intptr_t)arg);
}

/* A row in the Tab5 details that opens another panel (user data) */
static void link_row_cb(lv_event_t *e)
{
	lv_async_call(open_detail_async, lv_event_get_user_data(e));
}

static void cam_block_cb(lv_event_t *e)
{
	if (!real_touch(e)) {
		return;
	}
	camera_set_blocked(true);
	lv_obj_add_flag(s_cam_warn, LV_OBJ_FLAG_HIDDEN);
	ESP_LOGW(TAG, "camera locked from the red warning");
}

/* Full-screen red cover while anyone watches the camera, above everything (top layer); it also
 * swallows taps, so the dashboard cannot be used meanwhile, only the camera blocked */
static void cam_warning_build(void)
{
	s_cam_warn = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(s_cam_warn);
	lv_obj_set_size(s_cam_warn, lv_pct(100), lv_pct(100));
	lv_obj_set_style_bg_color(s_cam_warn, lv_color_hex(0xb3261e), 0);
	lv_obj_set_style_bg_opa(s_cam_warn, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_all(s_cam_warn, 40, 0);
	lv_obj_set_flex_flow(s_cam_warn, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(s_cam_warn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(s_cam_warn, 22, 0);
	lv_obj_add_flag(s_cam_warn, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_remove_flag(s_cam_warn, LV_OBJ_FLAG_SCROLLABLE);

	face_small(s_cam_warn, 5, ART_CAMERA);
	lv_obj_t *l = lv_label_create(s_cam_warn);
	lv_obj_set_style_text_font(l, font_44, 0);
	lv_obj_set_style_text_color(l, lv_color_white(), 0);
	lv_label_set_text(l, "Camera is on");

	l = lv_label_create(s_cam_warn);
	lv_obj_set_style_text_font(l, font_22, 0);
	lv_obj_set_style_text_color(l, lv_color_white(), 0);
	lv_label_set_text(l, "Someone is watching through the front camera");

	s_cam_who = lv_label_create(s_cam_warn);
	lv_obj_set_style_text_font(s_cam_who, font_20, 0);
	lv_obj_set_style_text_color(s_cam_who, lv_color_hex(0xffd6d2), 0);
	lv_label_set_text(s_cam_who, "");

	lv_obj_t *b = lv_obj_create(s_cam_warn);
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_style_pad_hor(b, 44, 0);
	lv_obj_set_style_pad_ver(b, 22, 0);
	lv_obj_set_style_margin_top(b, 18, 0);
	lv_obj_set_style_radius(b, 999, 0);
	lv_obj_set_style_bg_color(b, lv_color_white(), 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(0xffd6d2), LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(b, 16);
	lv_obj_add_event_cb(b, cam_block_cb, LV_EVENT_CLICKED, NULL);
	l = lv_label_create(b);
	lv_obj_set_style_text_font(l, font_26, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0xb3261e), 0);
	lv_label_set_text(l, "Lock camera");

	l = lv_label_create(s_cam_warn);
	lv_obj_set_style_text_font(l, font_17, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0xffd6d2), 0);
	lv_label_set_text(l, "Locking stops it at once. To unlock it later, tap \"Camera locked\" at the top.");

	lv_obj_add_flag(s_cam_warn, LV_OBJ_FLAG_HIDDEN);
}

static void cam_warning_update(void)
{
	if (!s_cam_warn) {
		return;
	}
	if (camera_live() && !camera_blocked()) {
		char who[64], buf[96];
		camera_viewer(who, sizeof who);
		snprintf(buf, sizeof buf, who[0] ? "Watching from %s" : "", who);
		if (strcmp(lv_label_get_text(s_cam_who), buf) != 0) {
			lv_label_set_text(s_cam_who, buf);
		}
		if (lv_obj_has_flag(s_cam_warn, LV_OBJ_FLAG_HIDDEN)) {
			ESP_LOGW(TAG, "camera on: red warning shown");
			lv_obj_remove_flag(s_cam_warn, LV_OBJ_FLAG_HIDDEN);
		}
	} else {
		lv_obj_add_flag(s_cam_warn, LV_OBJ_FLAG_HIDDEN);
	}
}

/* ======================= details panel ======================= */

static lv_obj_t *s_body;
/* Walkie-talkie panel (detail_talk), all NULL while it is closed */
static struct {
	lv_obj_t *dot, *status, *button, *button_text, *level, *volume, *off, *off_text;
	int look; /* 0: not drawn yet, 1 talking, 2 listening, 3 idle */
} s_talk;

static void close_detail(lv_event_t *e)
{
	if (e && lv_event_get_target(e) != lv_event_get_current_target(e)) {
		return; /* tap inside the panel, not on the dimmed background */
	}
	if (s_overlay) {
		lv_obj_delete(s_overlay);
		s_overlay = NULL;
	}
	memset(&s_talk, 0, sizeof s_talk);
	s_detail = DET_NONE;
}

static void d_heading(const char *s)
{
	lv_obj_t *l = lv_label_create(s_body);
	lv_obj_set_style_text_font(l, font_20, 0);
	lv_obj_set_style_text_color(l, C_ACCENT, 0);
	lv_obj_set_style_pad_top(l, 14, 0);
	lv_label_set_text(l, s);
}

static void d_text(const char *s, lv_color_t color)
{
	lv_obj_t *l = lv_label_create(s_body);
	lv_obj_set_width(l, lv_pct(100));
	lv_obj_set_style_text_font(l, font_17, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(l, s);
}

/* Label / value row; skipped when the value is empty */
static void d_kv(const char *label, const char *value)
{
	if (!value || !*value) {
		return;
	}
	lv_obj_t *r = lv_obj_create(s_body);
	lv_obj_remove_style_all(r);
	lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_border_color(r, C_LINE, 0);
	lv_obj_set_style_border_width(r, 1, 0);
	lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_pad_ver(r, 8, 0);
	passive(r);
	lv_obj_t *l = text(r, font_17, C_MUTED, 0, 0, label);
	lv_obj_set_width(l, lv_pct(38));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_t *v = text(r, font_17, C_TEXT, 0, 0, value);
	lv_obj_set_width(v, lv_pct(60));
	lv_obj_align(v, LV_ALIGN_TOP_RIGHT, 0, 0);
	lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
}

typedef struct {
	const char *key, *label;
} kv_t;

static void d_table(const cJSON *obj, const kv_t *t, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		d_kv(t[i].label, jstr(obj, t[i].key));
	}
}

static void detail_weather(void)
{
	const cJSON *s = doc(SRC_STATUS), *fc = doc(SRC_FORECAST);
	char a[96], b[160];
	d_heading("Now (homepi)");
	static const kv_t now[] = {{"weather_sky", "Sky"},          {"weather_temp", "Temperature"},
	                           {"weather_rain", "Rain"},        {"weather_rain_hours", "Rain hours"},
	                           {"weather_wind", "Wind"},        {"weather_sun", "Sunrise – sunset"}};
	d_table(s, now, sizeof now / sizeof now[0]);
	if (!fc) {
		d_text("Forecast not loaded yet.", C_MUTED);
		return;
	}
	const cJSON *h = cJSON_GetObjectItem(fc, "hourly");
	int i0 = forecast_now_index(fc);
	if (i0 >= 0) {
		d_heading("Next 12 hours");
		int n = cJSON_GetArraySize(cJSON_GetObjectItem(h, "time"));
		for (int i = i0; i < i0 + 12 && i < n; i++) {
			snprintf(a, sizeof a, "%.5s", arr_str(h, "time", i) + 11);
			snprintf(b, sizeof b, "%d° · %s · rain %.0f%% %.1f mm · wind %.0f km/h",
			         deg(arr_num(h, "temperature_2m", i)), weather_word((int)arr_num(h, "weather_code", i)),
			         arr_num(h, "precipitation_probability", i), arr_num(h, "precipitation", i),
			         arr_num(h, "wind_speed_10m", i));
			d_kv(a, b);
		}
	}
	const cJSON *d = cJSON_GetObjectItem(fc, "daily");
	int nd = cJSON_GetArraySize(cJSON_GetObjectItem(d, "time"));
	if (nd > 0) {
		d_heading("Next days");
	}
	for (int i = 0; i < nd; i++) {
		const char *date = arr_str(d, "time", i); /* 2026-12-11 */
		struct tm tm = {0};
		tm.tm_year = atoi(date) - 1900;
		tm.tm_mon = atoi(date + 5) - 1;
		tm.tm_mday = atoi(date + 8);
		mktime(&tm);
		snprintf(a, sizeof a, "%s %.2s.%.2s", i == 0 ? "Today" : DAYS[tm.tm_wday], date + 8, date + 5);
		snprintf(b, sizeof b, "%d…%d° · %s · rain %.0f%% %.1f mm · wind %.0f km/h · sun %.5s–%.5s",
		         deg(arr_num(d, "temperature_2m_min", i)), deg(arr_num(d, "temperature_2m_max", i)),
		         weather_word((int)arr_num(d, "weather_code", i)), arr_num(d, "precipitation_probability_max", i),
		         arr_num(d, "precipitation_sum", i), arr_num(d, "wind_speed_10m_max", i),
		         arr_str(d, "sunrise", i) + 11, arr_str(d, "sunset", i) + 11);
		d_kv(a, b);
	}
	struct tm tm;
	time_t at = s_docs->ok_at[SRC_FORECAST];
	localtime_r(&at, &tm);
	snprintf(b, sizeof b, "Forecast from Open-Meteo, loaded %02d:%02d.", tm.tm_hour, tm.tm_min);
	d_text(b, C_MUTED);
}

static int cmp_name(const void *a, const void *b)
{
	return strcmp(jstr(*(cJSON *const *)a, "name"), jstr(*(cJSON *const *)b, "name"));
}

static void detail_pi(void)
{
	const cJSON *s = doc(SRC_STATUS), *q = doc(SRC_QUICK), *c = doc(SRC_CONTAINERS);
	char buf[160];
	static const kv_t pi[] = {{"temp", "Temperature"},       {"power", "Power"},
	                          {"uptime", "Uptime"},          {"disk_free", "Free disk space"},
	                          {"containers", "Containers"},  {"bot", "Pandora bot"},
	                          {"last_morning", "Last morning message"}, {"updated", "Status written"}};
	d_table(s, pi, sizeof pi / sizeof pi[0]);
	const cJSON *stopped = cJSON_GetObjectItem(s, "stopped");
	if (cJSON_GetArraySize(stopped) > 0) {
		buf[0] = '\0';
		const cJSON *it;
		cJSON_ArrayForEach(it, stopped)
		{
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "%s%s", *buf ? ", " : "",
			         cJSON_IsString(it) ? it->valuestring : "?");
		}
		d_kv("Stopped", buf);
	}
	if (q) {
		d_heading("CPU and memory (Glances)");
		d_kv("Model", jstr(q, "cpu_name"));
		snprintf(buf, sizeof buf, "%.0f %% · %d cores · %.0f of %.0f MHz", jnum(q, "cpu", 0),
		         (int)jnum(q, "cpu_log_core", 0), jnum(q, "cpu_hz_current", 0) / 1e6, jnum(q, "cpu_hz", 0) / 1e6);
		d_kv("CPU", buf);
		snprintf(buf, sizeof buf, "%.1f", jnum(q, "load", 0));
		d_kv("Load", buf);
		snprintf(buf, sizeof buf, "%.0f %% · swap %.0f %%", jnum(q, "mem", 0), jnum(q, "swap", 0));
		d_kv("Memory", buf);
	}
	if (s_pi_net >= 0) {
		char r[16];
		rate_text(s_pi_net, r, sizeof r);
		d_kv("Pi's own traffic", r);
	}
	if (s_inet_loss >= 0) {
		if (s_inet_ms >= 0) {
			snprintf(buf, sizeof buf, "%.1f ms average, %.1f ms worst, %.0f%% lost (10 pings, last minute)", s_inet_ms,
			         s_inet_max, s_inet_loss);
		} else {
			snprintf(buf, sizeof buf, "no answer (10 pings, last minute)");
		}
		d_kv("Internet", buf);
	}
	int n = cJSON_GetArraySize(c);
	if (n > 0) {
		d_heading("Containers");
		cJSON **items = malloc(n * sizeof *items);
		if (!items) {
			return;
		}
		int i = 0;
		cJSON *it;
		cJSON_ArrayForEach(it, (cJSON *)c) items[i++] = it;
		qsort(items, n, sizeof *items, cmp_name);
		for (i = 0; i < n; i++) {
			snprintf(buf, sizeof buf, "%s · %.1f%% CPU · up %s", jstr(items[i], "status"),
			         jnum(items[i], "cpu_percent", 0), jstr(items[i], "uptime"));
			d_kv(jstr(items[i], "name"), buf);
		}
		free(items);
	}
}

static void detail_claude(void)
{
	static const kv_t t[] = {
		{"claude_plan", "Plan"},
		{"claude_5h_left", "Session left"},
		{"claude_5h_reset", "Session resets"},
		{"claude_week_left", "Weekly left"},
		{"claude_week_reset", "Weekly resets"},
		{"claude_week_pace", "Weekly pace"},
		{"claude_calls_today", "Pandora calls today"},
		{"claude_tokens_today", "Pandora tokens today"},
		{"claude_cost_today", "Pandora cost today"},
		{"claude_calls_week", "Pandora calls this week"},
		{"claude_cost_month", "Pandora cost this month"},
		{"claude_mac_today", "Mac today"},
		{"claude_mac_30d", "Mac last 30 days"},
		{"claude_mac_updated", "Mac usage updated"},
		{"claude_top_model", "Top model"},
		{"claude_limits_updated", "Limits updated"},
	};
	d_table(doc(SRC_STATUS), t, sizeof t / sizeof t[0]);
}

static const kv_t RECEIPTS_KV[] = {{"month", "This month"}, {"waiting", "Waiting"},       {"last", "Last receipt"},
                                   {"documents", "Documents"}, {"bank_sync", "Bank sync"}, {"updated", "Updated"}};

static void detail_budget(void)
{
	static const kv_t t[] = {
		{"balance", "Balance"},          {"month_in", "In this month"},   {"month_out", "Out this month"},
		{"month_saved", "Saved this month"}, {"last_month_out", "Out last month"}, {"avg_out_3m", "Average out (3 months)"},
		{"top_month", "Top categories"}, {"uncategorized", "Uncategorized"}, {"updated", "Updated"},
	};
	const cJSON *f = doc(SRC_FINANCE);
	if (f && *jstr(f, "last_tx_payee")) {
		char buf[200];
		snprintf(buf, sizeof buf, "%s %s · %s · %s", jstr(f, "last_tx_payee"), jstr(f, "last_tx_amount"),
		         jstr(f, "last_tx_category"), jstr(f, "last_tx_date"));
		d_kv("Last transaction", buf);
	}
	d_table(f, t, sizeof t / sizeof t[0]);
	d_heading("Receipts");
	d_table(doc(SRC_RECEIPTS), RECEIPTS_KV, sizeof RECEIPTS_KV / sizeof RECEIPTS_KV[0]);
}

static int cmp_added_desc(const void *a, const void *b)
{
	return strcmp(jstr(*(cJSON *const *)b, "added"), jstr(*(cJSON *const *)a, "added"));
}

static void song_meta(const cJSON *s, char *out, size_t size, bool long_form)
{
	const char *added = jstr(s, "added");
	int secs = (int)jnum(s, "seconds", 0);
	char day[8] = "";
	if (strlen(added) >= 10) {
		snprintf(day, sizeof day, "%.2s.%.2s", added + 8, added + 5);
	}
	if (long_form) {
		snprintf(out, size, "added %s · %d:%02d · %.0f notes · %s", day, secs / 60, secs % 60, jnum(s, "notes", 0),
		         jstr(s, "source"));
	} else {
		snprintf(out, size, "%s · %d:%02d · %s", day, secs / 60, secs % 60, jstr(s, "source"));
	}
}

/* Songs newest first; caller frees */
cJSON **ui_songs(int *n_out)
{
	const cJSON *songs = doc(SRC_SONGS);
	int n = cJSON_GetArraySize(songs);
	*n_out = 0;
	if (n == 0) {
		return NULL;
	}
	cJSON **items = malloc(n * sizeof *items);
	if (!items) {
		return NULL;
	}
	int i = 0;
	cJSON *it;
	cJSON_ArrayForEach(it, (cJSON *)songs) items[i++] = it;
	qsort(items, n, sizeof *items, cmp_added_desc);
	*n_out = n;
	return items;
}

static void detail_piano(void)
{
	int n;
	cJSON **songs = ui_songs(&n);
	char meta[96];
	for (int i = 0; i < n; i++) {
		song_meta(songs[i], meta, sizeof meta, true);
		d_kv(jstr(songs[i], "title"), meta);
	}
	free(songs);
	if (n == 0) {
		d_text("No songs.", C_MUTED);
	} else if (offline_song_count() > 0) {
		char note[96];
		int on_card = LV_MIN(offline_song_count(), n);
		snprintf(note, sizeof note, "%d of %d on the SD card: these also play when homepi is off.", on_card, n);
		d_text(note, C_MUTED);
	}
}

static art_t cat_mood(const char **why);

static void detail_pandora(void)
{
	const char *why;
	cat_mood(&why);
	pandora_panel(s_body, why);
	d_heading("Numbers");
	static const kv_t t[] = {
		{"bot", "Bot"},
		{"sent_today", "Sent today"},
		{"sent_week", "Sent this week"},
		{"sent_total", "Sent in total"},
		{"messages_today", "Messages received today"},
		{"messages_week", "Messages this week"},
		{"messages_total", "Messages in total"},
		{"reminders", "Reminders set"},
		{"users_today", "Users today"},
		{"users_allowed", "Users allowed"},
		{"users_pending", "Users waiting"},
		{"last_activity", "Last activity"},
		{"last_morning", "Last morning message"},
	};
	d_table(doc(SRC_STATUS), t, sizeof t / sizeof t[0]);
	const cJSON *items = cJSON_GetObjectItem(doc(SRC_REMINDERS), "items"), *it;
	if (cJSON_GetArraySize(items) > 0) {
		d_heading("Reminders with a time");
		cJSON_ArrayForEach(it, items)
		{
			char when[40];
			time_t at = (time_t)jnum(it, "at", 0);
			struct tm tm;
			localtime_r(&at, &tm);
			snprintf(when, sizeof when, "%d %.3s %02d:%02d", tm.tm_mday, MONTHS[tm.tm_mon], tm.tm_hour, tm.tm_min);
			d_kv(when, jstr(it, "text"));
		}
	}
}

static void detail_lotto(void)
{
	static const kv_t t[] = {
		{"last_draw", "Last draw"},  {"plus", "Lotto Plus"},          {"prizes", "Prizes"},
		{"my_sets", "My numbers"},   {"my_won", "My winnings"},       {"next_lotto", "Next Lotto"},
		{"next_euro", "Next Eurojackpot"}, {"spent_month", "Spent this month"}, {"updated", "Updated"},
	};
	d_table(doc(SRC_LOTTO), t, sizeof t / sizeof t[0]);
}

static void when_text(time_t ts, char *out, size_t size);

static void detail_devices(void)
{
	const cJSON *d = doc(SRC_DEVICES);
	char buf[96];
	snprintf(buf, sizeof buf, "%s, scanned %s", jstr(d, "count"), jstr(d, "updated"));
	d_kv("Online", buf);
	const cJSON *it;
	bool first = true;
	cJSON_ArrayForEach(it, cJSON_GetObjectItem(d, "devices"))
	{
		if (first) { /* summary row */
			first = false;
			continue;
		}
		snprintf(buf, sizeof buf, "%s  %s", jstr(it, "ip"), jstr(it, "mac"));
		if (*jstr(it, "since")) {
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " · here since %s", jstr(it, "since"));
		}
		d_kv(jstr(it, "name"), buf);
	}
	const cJSON *events = cJSON_GetObjectItem(d, "events");
	if (cJSON_GetArraySize(events) > 0) {
		d_heading("Came and left");
		cJSON_ArrayForEach(it, events)
		{
			char when[16];
			when_text((time_t)jnum(it, "ts", 0), when, sizeof when);
			snprintf(buf, sizeof buf, "%s %s", !strcmp(jstr(it, "event"), "left") ? "left" : "came", when);
			d_kv(jstr(it, "name"), buf);
		}
	}
}

static void detail_diet(void)
{
	const cJSON *d = doc(SRC_DIET);
	if (!d) {
		d_text("No menu: the Pi does not publish diet.json yet.", C_MUTED);
		return;
	}
	char buf[200];
	const cJSON *day;
	cJSON_ArrayForEach(day, cJSON_GetObjectItem(d, "days"))
	{
		day_title(day, buf, sizeof buf);
		d_heading(buf);
		const cJSON *m;
		cJSON_ArrayForEach(m, cJSON_GetObjectItem(day, "meals"))
		{
			const char *status = meal_status_text(jstr(m, "status"));
			snprintf(buf, sizeof buf, "%s %s%s%s", jstr(m, "time"), jstr(m, "meal"), *status ? " · " : "", status);
			char val[320];
			const char *thermo = strcmp(jstr(m, "thermo"), "WARM") == 0   ? " · heat up"
			                     : strcmp(jstr(m, "thermo"), "COLD") == 0 ? " · cold"
			                                                               : "";
			if (jnum(m, "kcal", 0) > 0) {
				snprintf(val, sizeof val, "%s\n%.0f kcal · protein %.0f g · fat %.0f g · carbs %.0f g%s",
				         jstr(m, "name"), jnum(m, "kcal", 0), jnum(m, "protein", 0), jnum(m, "fat", 0),
				         jnum(m, "carbs", 0), thermo);
			} else {
				snprintf(val, sizeof val, "%s", *jstr(m, "name") ? jstr(m, "name") : "(dish unknown)");
			}
			d_kv(buf, val);
		}
	}
	snprintf(buf, sizeof buf, "Catering until %s. Mark meals as eaten in Telegram (Pandora).", jstr(d, "end"));
	d_text(buf, C_MUTED);
}

static void cam_button(lv_obj_t *parent, const char *text, bool primary, int choice)
{
	lv_obj_t *b = lv_obj_create(parent);
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_style_pad_hor(b, 32, 0);
	lv_obj_set_style_pad_ver(b, 18, 0);
	lv_obj_set_style_radius(b, 999, 0);
	lv_obj_set_style_bg_color(b, primary ? C_ACCENT : C_PANEL2, 0);
	lv_obj_set_style_bg_color(b, C_LINE, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(b, C_LINE, 0);
	lv_obj_set_style_border_width(b, primary ? 0 : 1, 0);
	lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(b, 10);
	lv_obj_add_event_cb(b, cam_choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)choice);
	lv_obj_t *l = lv_label_create(b);
	lv_obj_set_style_text_font(l, font_22, 0);
	lv_obj_set_style_text_color(l, primary ? C_ON_ACCENT : C_TEXT, 0);
	lv_label_set_text(l, text);
}

/* Alerts from Pandora (homepi): newest first, coloured by level */
static void detail_alerts(void)
{
	const cJSON *al = doc(SRC_ALERTS);
	const cJSON *items = al ? cJSON_GetObjectItem(al, "items") : NULL;
	if (!items || cJSON_GetArraySize(items) == 0) {
		d_text("Nothing in the last 24 hours.", C_MUTED);
		return;
	}
	const cJSON *it;
	cJSON_ArrayForEach(it, items)
	{
		const char *lv = jstr(it, "level");
		char line[200];
		snprintf(line, sizeof line, "%s  %s", jstr(it, "when"), jstr(it, "text"));
		d_text(line, strcmp(lv, "bad") == 0 ? C_BAD : strcmp(lv, "warn") == 0 ? C_WARN : C_TEXT);
	}
	d_text("Pandora also sends these on Telegram. Kept for 24 hours.", C_MUTED);
}

/* Lock / unlock the camera. Only a finger on the Tab5 changes it (remote /tap presses are ignored). */
static void detail_camera(void)
{
	bool locked = camera_blocked();
	d_text(locked ? "The camera is locked: nobody can watch through it, from home or through Tailscale. "
	                "The tab5.local page says it is locked."
	              : "The camera is unlocked: it can be watched from home (tab5.local) and through Tailscale "
	                "(homepi). Lock it now to keep it off; while anyone watches, this screen turns red.",
	       C_TEXT);
	d_text("Only this screen can lock or unlock it.", C_MUTED);
	lv_obj_t *r = lv_obj_create(s_body);
	lv_obj_remove_style_all(r);
	lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_pad_top(r, 24, 0);
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_column(r, 16, 0);
	lv_obj_set_style_pad_row(r, 16, 0);
	lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
	if (locked) {
		cam_button(r, "Unlock camera", true, 0);
		cam_button(r, "Keep locked", false, 2);
	} else {
		cam_button(r, "Lock camera", true, 1);
		cam_button(r, "Keep unlocked", false, 2);
	}
}

/* The year in review: homepi (year_review.py) decides the sections and their label / value rows */
static void detail_year(void)
{
	const cJSON *y = doc(SRC_YEAR), *sec, *it;
	if (!cJSON_IsTrue(cJSON_GetObjectItem(y, "available"))) {
		d_text("Open from 1 December to 31 January.", C_MUTED);
		return;
	}
	cJSON_ArrayForEach(sec, cJSON_GetObjectItem(y, "sections"))
	{
		d_heading(jstr(sec, "title"));
		cJSON_ArrayForEach(it, cJSON_GetObjectItem(sec, "rows"))
		{
			const char *label = cJSON_GetStringValue(cJSON_GetArrayItem(it, 0));
			d_kv(label ? label : "", cJSON_GetStringValue(cJSON_GetArrayItem(it, 1)));
		}
	}
}

/* ---------- guest Wi-Fi code ---------- */

#define GUEST_BOX      400
#define GUEST_CLOSE_MS (2 * 60 * 1000)

/* Over the code in screenshots (ui_snapshot()): the password must not leave through the network */
static lv_obj_t *s_qr_cover;

static void qr_cover_gone(lv_event_t *e)
{
	s_qr_cover = NULL;
}

/* Append s to a Wi-Fi code, with a backslash before the characters that mean something in it */
static void wifi_escape(char *out, size_t size, const char *s)
{
	size_t n = strlen(out);
	for (; *s && n + 3 < size; s++) {
		if (strchr("\\;,:\"", *s)) {
			out[n++] = '\\';
		}
		out[n++] = *s;
	}
	out[n] = 0;
}

static void detail_guest(void)
{
	bool own = creds_guest_ssid()[0];
	const char *ssid = own ? creds_guest_ssid() : creds_ssid();
	const char *pass = own ? creds_guest_password() : creds_password();
	if (!*ssid) {
		d_text("Wi-Fi is not set up on this Tab5.", C_MUTED);
		return;
	}
	char code[400];
	snprintf(code, sizeof code, "WIFI:T:%s;S:", *pass ? "WPA" : "nopass");
	wifi_escape(code, sizeof code, ssid);
	if (*pass) {
		strlcat(code, ";P:", sizeof code);
		wifi_escape(code, sizeof code, pass);
	}
	strlcat(code, ";;", sizeof code);

	lv_obj_t *r = row(s_body, 32);
	lv_obj_set_width(r, lv_pct(100));
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_row(r, 20, 0);
	lv_obj_t *b = box(r, 0, 0, GUEST_BOX, GUEST_BOX, lv_color_white(), 16);
	lv_obj_t *qr = lv_qrcode_create(b);
	lv_qrcode_set_size(qr, GUEST_BOX - 48); /* the white border is part of the code */
	lv_result_t ok = lv_qrcode_update(qr, code, strlen(code));
	memset(code, 0, sizeof code);
	lv_obj_center(qr);
	s_qr_cover = box(b, 0, 0, GUEST_BOX, GUEST_BOX, lv_color_white(), 16);
	lv_obj_add_event_cb(s_qr_cover, qr_cover_gone, LV_EVENT_DELETE, NULL);
	lv_obj_center(text(s_qr_cover, font_20, lv_color_black(), 0, 0, "Hidden in screenshots"));
	lv_obj_add_flag(s_qr_cover, LV_OBJ_FLAG_HIDDEN);

	lv_obj_t *col = lv_obj_create(r);
	lv_obj_remove_style_all(col);
	passive(col);
	lv_obj_set_size(col, 400, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(col, 14, 0);
	text(col, font_26, C_TEXT, 0, 0, ssid);
	lv_obj_t *l = text(col, font_20, C_TEXT, 0, 0,
	                   ok == LV_RESULT_OK ? "Point a phone's camera at the code and tap the message to join."
	                                      : "The code could not be drawn.");
	lv_obj_set_width(l, lv_pct(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	l = text(col, font_17, C_MUTED, 0, 0, "Closes by itself after 2 minutes.");
	lv_obj_set_width(l, lv_pct(100));
}

/* ---------- walkie-talkie (talk.c) ---------- */

static bool s_talk_auto; /* the panel opened by itself because someone started talking */

static void talk_button_cb(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESSED) {
		if (real_touch(e)) {
			s_talk_auto = false;
			talk_press(true);
		}
	} else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST || code == LV_EVENT_DELETE) {
		talk_press(false); /* also when the panel closes or the screen turns under the finger */
	}
}

/* user data: -10 / +10 volume, 0 = do not disturb on or off */
static void talk_setting_cb(lv_event_t *e)
{
	int step = (int)(intptr_t)lv_event_get_user_data(e);
	talk_info_t t = talk_info();
	if (!real_touch(e)) {
		return;
	}
	s_talk_auto = false;
	if (step) {
		talk_set_volume(t.volume + step);
	} else {
		talk_set_off(!t.off);
	}
}

static lv_obj_t *talk_small_button(lv_obj_t *parent, const char *label, int step, lv_obj_t **text_out)
{
	lv_obj_t *b = lv_obj_create(parent);
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, LV_SIZE_CONTENT, 64);
	lv_obj_set_style_min_width(b, 64, 0);
	lv_obj_set_style_pad_hor(b, 24, 0);
	lv_obj_set_style_radius(b, 32, 0);
	lv_obj_set_style_bg_color(b, C_PANEL2, 0);
	lv_obj_set_style_bg_color(b, C_LINE, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(b, C_LINE, 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(b, talk_setting_cb, LV_EVENT_CLICKED, (void *)(intptr_t)step);
	lv_obj_t *l = text(b, font_22, C_TEXT, 0, 0, label);
	lv_obj_center(l);
	if (text_out) {
		*text_out = l;
	}
	return b;
}

static void set_if_changed(lv_obj_t *label, const char *s)
{
	if (label && strcmp(lv_label_get_text(label), s) != 0) {
		lv_label_set_text(label, s);
	}
}

static void talk_update(void)
{
	if (s_detail != DET_TALK || !s_talk.button) {
		return;
	}
	talk_info_t t = talk_info();
	char buf[128];
	lv_color_t c = C_MUTED;
	if (t.mic) {
		strlcpy(buf, "Your microphone is on", sizeof buf);
		c = C_BAD;
	} else if (t.incoming) {
		snprintf(buf, sizeof buf, "%s is talking", t.who);
		c = C_ACCENT;
	} else if (t.note[0]) {
		strlcpy(buf, t.note, sizeof buf);
		c = C_WARN;
	} else if (t.off) {
		strlcpy(buf, "Do not disturb: nobody can talk to this Tab5", sizeof buf);
		c = C_WARN;
	} else if (t.listeners > 0) {
		snprintf(buf, sizeof buf, t.listeners == 1 ? "Someone is listening on homepi" : "%d are listening on homepi",
		         t.listeners);
		c = C_OK;
	} else {
		strlcpy(buf, "Nobody has the page open right now", sizeof buf);
	}
	/* Setting a style redraws the object even when nothing changed, and this runs ten times a second */
	int look = t.mic ? 1 : t.incoming ? 2 : 3;
	bool new_status = strcmp(lv_label_get_text(s_talk.status), buf) != 0;
	if (new_status || look != s_talk.look) {
		s_talk.look = look;
		set_if_changed(s_talk.status, buf);
		set_dot(s_talk.dot, c);
		lv_obj_set_style_bg_color(s_talk.button, t.mic ? C_BAD : t.incoming ? C_PANEL2 : C_ACCENT, 0);
		lv_obj_set_style_text_color(s_talk.button_text,
		                            t.mic ? lv_color_white() : t.incoming ? C_MUTED : C_ON_ACCENT, 0);
	}
	set_if_changed(s_talk.button_text, t.mic ? "Talking… let go to finish" : t.incoming ? "Listening…" : "Hold to talk");
	lv_bar_set_value(s_talk.level, t.mic ? t.level : 0, LV_ANIM_OFF);
	snprintf(buf, sizeof buf, "Volume %d%%", t.volume);
	set_if_changed(s_talk.volume, buf);
	set_if_changed(s_talk.off_text, t.off ? "Turn off Do not disturb" : "Do not disturb");
}

/* Every 100 ms: keeps the panel live and opens it when someone starts talking to the Tab5 */
static void talk_tick(lv_timer_t *timer)
{
	talk_info_t t = talk_info();
	if (t.incoming && s_detail == DET_NONE) {
		open_detail(DET_TALK);
		s_talk_auto = true;
	} else if (s_talk_auto && s_detail == DET_TALK && !t.incoming && !t.mic && t.idle_s > 30) {
		close_detail(NULL);
	}
	talk_update();
}

static void detail_talk(void)
{
	s_talk_auto = false;
	lv_obj_t *r = row(s_body, 12);
	s_talk.dot = box(r, 0, 0, 12, 12, C_MUTED, LV_RADIUS_CIRCLE);
	s_talk.status = text(r, font_22, C_TEXT, 0, 0, "");

	lv_obj_t *b = lv_obj_create(s_body);
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, lv_pct(100), 230);
	lv_obj_set_style_margin_top(b, 18, 0);
	lv_obj_set_style_radius(b, 24, 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLL_CHAIN); /* a moving finger must not scroll the panel and cut us off */
	lv_obj_add_event_cb(b, talk_button_cb, LV_EVENT_ALL, NULL);
	s_talk.button = b;
	s_talk.button_text = text(b, font_34, C_TEXT, 0, 0, "");
	lv_obj_center(s_talk.button_text);

	s_talk.level = bar(s_body, 0, 0, 100);
	lv_obj_set_width(s_talk.level, lv_pct(100));
	lv_obj_set_style_margin_ver(s_talk.level, 14, 0);

	r = row(s_body, 14);
	lv_obj_set_width(r, lv_pct(100));
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_row(r, 12, 0);
	talk_small_button(r, "–", -10, NULL);
	s_talk.volume = text(r, font_22, C_TEXT, 0, 0, "");
	talk_small_button(r, "+", 10, NULL);
	s_talk.off = talk_small_button(r, "", 0, &s_talk.off_text);

	text(s_body, font_17, C_MUTED, 0, 0, "");
	d_text("Open \"Talk to the Tab5\" on homepi to answer from a computer or phone. "
	       "The microphone is on only while you hold the button.", C_MUTED);
	talk_update();
}

static void link_row(const char *label, detail_t d)
{
	lv_obj_t *b = lv_obj_create(s_body);
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_pad_all(b, 16, 0);
	lv_obj_set_style_margin_bottom(b, 10, 0);
	lv_obj_set_style_radius(b, 14, 0);
	lv_obj_set_style_bg_color(b, C_PANEL2, 0);
	lv_obj_set_style_bg_color(b, C_LINE, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(b, C_LINE, 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(b, link_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)d);
	text(b, font_20, C_TEXT, 0, 0, label);
}

static void detail_device(void)
{
	char buf[160];
	link_row(camera_blocked() ? "Camera: locked  ›" : "Camera: unlocked  ›", DET_CAMERA);
	link_row("Guest Wi-Fi code  ›", DET_GUEST);
	struct tm tm;
	if (time_ok(&tm)) {
		strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S (synced over NTP)", &tm);
	} else {
		snprintf(buf, sizeof buf, "not synced yet");
	}
	d_kv("Time", buf);
	const char *states[] = {"off", "not set up (secrets.h)", "connecting", "connected", "Wi-Fi chip error"};
	d_kv("Wi-Fi", states[tab5_wifi_state()]);
	esp_netif_ip_info_t ip;
	esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
	if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr) {
		snprintf(buf, sizeof buf, IPSTR " (remote: http://" IPSTR "/)", IP2STR(&ip.ip), IP2STR(&ip.ip));
		d_kv("Address", buf);
	}
	wifi_ap_record_t ap;
	if (tab5_wifi_state() == WIFI_STATE_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
		snprintf(buf, sizeof buf, "%d dBm, channel %d", ap.rssi, ap.primary);
		d_kv("Signal", buf);
	}
	batt_info_t bi = battery_info();
	battery_text(&bi, buf, sizeof buf);
	d_kv("Battery", buf);
	if (bi.state != BATT_UNKNOWN && bi.state != BATT_NONE) {
		snprintf(buf, sizeof buf, "%.0f of 2000 mAh left (counted), %.2f V, %+.0f mA (+ = charging)", bi.mah_left,
		         bi.volts, bi.ma);
		d_kv("Battery details", buf);
		if (bi.limit < 100) {
			snprintf(buf, sizeof buf, "%s: stops at %d%%, starts again at %d%%", bi.paused ? "paused" : "allowed", bi.limit,
			         bi.limit - BATT_LIMIT_BAND);
			d_kv("Charging", buf);
		}
		snprintf(buf, sizeof buf, "processor %d MHz, Wi-Fi power save %s", power_cpu_mhz(), power_wifi_ps());
		d_kv("Power saving", buf);
		/* What uses it: average draw measured per condition while on battery */
		batt_load_t loads[BATT_LOADS];
		int n = battery_loads(loads);
		for (int i = 0; i < n; i++) {
			if (loads[i].samples < 30) {
				continue; /* under a minute of data */
			}
			char label[48];
			if (loads[i].brightness == 0) {
				snprintf(label, sizeof label, "Screen off%s", loads[i].camera ? " + camera" : "");
			} else {
				snprintf(label, sizeof label, "Screen %d%%%s", loads[i].brightness, loads[i].camera ? " + camera" : "");
			}
			snprintf(buf, sizeof buf, "%.0f mA (%.1f W): a full battery lasts %.1f h", loads[i].ma,
			         loads[i].ma * bi.volts / 1000, battery_hours_at(loads[i].ma));
			d_kv(label, buf);
		}
		if (n == 0) {
			d_text("Power use per screen brightness and camera shows here after a few minutes on battery.", C_MUTED);
		}
	}
	const esp_app_desc_t *app = esp_app_get_description();
	snprintf(buf, sizeof buf, "%s, built %s %s", app->version, app->date, app->time);
	d_kv("Firmware", buf);
	int64_t up = esp_timer_get_time() / 1000000;
	snprintf(buf, sizeof buf, "%lldd %lldh %lldm", up / 86400, up / 3600 % 24, up / 60 % 60);
	d_kv("Uptime", buf);
	snprintf(buf, sizeof buf, "%u KB free, internal %u KB", (unsigned)(esp_get_free_heap_size() / 1024),
	         (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
	d_kv("Memory", buf);
	float x, y, z;
	orient_accel(&x, &y, &z);
	snprintf(buf, sizeof buf, "%d° %s · accel %.2f %.2f %.2f g", s_rot, s_forced >= 0 ? "(forced)" : "(auto)", x, y,
	         z);
	d_kv("Rotation", buf);
}

static void detail_sources(void)
{
	char buf[96];
	for (int i = 0; i < SRC_COUNT; i++) {
		struct tm tm;
		localtime_r(&s_docs->ok_at[i], &tm);
		if (s_docs->saved[i]) {
			snprintf(buf, sizeof buf, "from the SD card, %d.%02d. %02d:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
		} else if (!s_docs->ok_at[i]) {
			snprintf(buf, sizeof buf, s_docs->failed[i] ? "failing, never loaded" : "not loaded yet");
		} else if (s_docs->failed[i]) {
			snprintf(buf, sizeof buf, "failing, last good %02d:%02d", tm.tm_hour, tm.tm_min);
		} else {
			snprintf(buf, sizeof buf, "ok, %02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
		}
		d_kv(HOMEPI_SRC_NAME[i], buf);
	}
	snprintf(buf, sizeof buf, "Every %d s from %s; forecast every %d min.", REFRESH_SECONDS, creds_homepi(),
	         FORECAST_SECONDS / 60);
	d_text(buf, C_MUTED);
}

/* ======================= settings ======================= */
/* Opened from "homepi" in the header (the gear in portrait). Kept in NVS; only the touch screen changes them. */

typedef enum { THEME_GRAPHITE, THEME_MIDNIGHT, THEME_PAPER, THEME_COUNT } theme_t;
/* bg, panel, panel2, line, text, muted, accent, on_accent, ok, warn, bad, purple, blue */
static const uint32_t THEME_HEX[THEME_COUNT][13] = {
	[THEME_GRAPHITE] = {0x151412, 0x211f1c, 0x2b2824, 0x3a3631, 0xf3ede4, 0xa39a8c, 0xf2a93b, 0x2b1c06, 0x8fd07f,
	                    0xff8a4c, 0xff6b5e, 0xc39bff, 0x4cc2ff},
	[THEME_MIDNIGHT] = {0x0e1420, 0x162033, 0x1d2940, 0x2a3a5a, 0xe8eefc, 0x8a9bbd, 0x5cb8ff, 0x06223a, 0x4fd18b,
	                    0xffc24c, 0xff5d6c, 0xb48cff, 0x8fe3ff},
	[THEME_PAPER] = {0xf4efe6, 0xfbf8f2, 0xece5d8, 0xd9cfbf, 0x1f1b16, 0x6b6257, 0xc2410c, 0xffffff, 0x2f7d32,
	                 0xb45309, 0xc62828, 0x7c4dbd, 0x1d6fb8},
};
palette_t g_pal;

static void theme_apply(int t)
{
	const uint32_t *h = THEME_HEX[t >= 0 && t < THEME_COUNT ? t : THEME_GRAPHITE];
	g_pal = (palette_t){
		.bg = lv_color_hex(h[0]),     .panel = lv_color_hex(h[1]),     .panel2 = lv_color_hex(h[2]),
		.line = lv_color_hex(h[3]),   .text = lv_color_hex(h[4]),      .muted = lv_color_hex(h[5]),
		.accent = lv_color_hex(h[6]), .on_accent = lv_color_hex(h[7]), .ok = lv_color_hex(h[8]),
		.warn = lv_color_hex(h[9]),   .bad = lv_color_hex(h[10]),      .purple = lv_color_hex(h[11]),
		.blue = lv_color_hex(h[12]),
	};
}

#define SETTINGS_VERSION 1
static struct {
	uint8_t version, view, theme, day, night, from, to, off_min; /* off_min 0: never */
	int16_t rot;                                                /* -1: turn with the Tab5 */
	uint8_t diet;                                               /* 0: no meals anywhere (added later: */
	uint8_t big;                                                /* 1: Living room text size */
	uint8_t charge;                                             /* charge limit in %, 100: to full */
	uint8_t hush;                                               /* 1: Pandora's new messages do not stand out */
} s_set = {SETTINGS_VERSION, VIEW_BENTO, THEME_GRAPHITE, BRIGHTNESS_DAY, /* older blobs are a prefix) */
           BRIGHTNESS_NIGHT, NIGHT_FROM_HOUR, NIGHT_TO_HOUR, SCREEN_OFF_SECONDS / 60, -1, 1, 0, CHARGE_LIMIT, 0};

static void settings_load(void)
{
	nvs_handle_t h;
	if (nvs_open("ui", NVS_READONLY, &h) != ESP_OK) {
		return;
	}
	typeof(s_set) got;
	size_t size = sizeof got;
	uint8_t view;
	if (nvs_get_blob(h, "set", &got, &size) == ESP_OK && size <= sizeof got && got.version == SETTINGS_VERSION) {
		memcpy(&s_set, &got, size); /* fields added since keep their defaults */
	} else if (nvs_get_u8(h, "view", &view) == ESP_OK) { /* before Settings there was only the view */
		s_set.view = view;
	}
	nvs_close(h);
	if (s_set.view >= VIEW_COUNT) {
		s_set.view = VIEW_BENTO;
	}
}

static void settings_save(void)
{
	nvs_handle_t h;
	if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_blob(h, "set", &s_set, sizeof s_set);
		nvs_commit(h);
		nvs_close(h);
	}
}

static bool diet_shown(void)
{
	return s_set.diet;
}

static bool is_night(int hour)
{
	return s_set.from > s_set.to ? hour >= s_set.from || hour < s_set.to : hour >= s_set.from && hour < s_set.to;
}

typedef struct {
	const char *label;
	int value;
} opt_t;

enum { SET_VIEW, SET_SIZE, SET_THEME, SET_DIET, SET_ROT, SET_DAY, SET_NIGHT, SET_FROM, SET_TO, SET_OFF, SET_CHARGE, SET_TALK, SET_PANDORA, SET_N };
static const opt_t OPT_VIEW[] = {{"Bento", VIEW_BENTO}, {"Term", VIEW_TERM}, {"Words", VIEW_WORDS}, {"Pandora", VIEW_PANDORA}};
static const opt_t OPT_THEME[] = {{"Graphite", THEME_GRAPHITE}, {"Midnight", THEME_MIDNIGHT}, {"Paper", THEME_PAPER}};
static const opt_t OPT_ROT[] = {{"With the Tab5", -1}, {"Stay as now", 1}};
static const opt_t OPT_DAY[] = {{"50%", 50}, {"65%", 65}, {"80%", 80}, {"100%", 100}};
static const opt_t OPT_NIGHT[] = {{"5%", 5}, {"15%", 15}, {"30%", 30}, {"50%", 50}};
static const opt_t OPT_FROM[] = {{"21:00", 21}, {"22:00", 22}, {"23:00", 23}, {"0:00", 0}};
static const opt_t OPT_TO[] = {{"6:00", 6}, {"7:00", 7}, {"8:00", 8}};
static const opt_t OPT_OFF[] = {{"2 min", 2}, {"10 min", 10}, {"30 min", 30}, {"Never", 0}};
static const opt_t OPT_CHARGE[] = {{"Keep at 75-80%", 80}, {"To full", 100}};
static const opt_t OPT_TALK[] = {{"On", 0}, {"Do not disturb", 1}};
static const opt_t OPT_PANDORA[] = {{"Speaks up", 0}, {"Stays quiet", 1}};
static const opt_t OPT_DIET[] = {{"Show", 1}, {"Hide", 0}};
static const opt_t OPT_SIZE[] = {{"Normal", 0}, {"Living room", 1}};
static const struct {
	const char *label;
	art_t art;
	const opt_t *opt;
	int n;
} SETTING[SET_N] = {
#define OPTS(a) a, sizeof a / sizeof a[0]
	[SET_VIEW] = {"View", ART_TABLET, OPTS(OPT_VIEW)},
	[SET_SIZE] = {"Text size", ART_BOOK, OPTS(OPT_SIZE)},
	[SET_THEME] = {"Colours", ART_PAINT, OPTS(OPT_THEME)},
	[SET_DIET] = {"Diet and meals", ART_CHEF, OPTS(OPT_DIET)},
	[SET_ROT] = {"Screen turns", ART_STRETCH, OPTS(OPT_ROT)},
	[SET_DAY] = {"Brightness by day", ART_SUN, OPTS(OPT_DAY)},
	[SET_NIGHT] = {"Brightness at night", ART_NIGHT, OPTS(OPT_NIGHT)},
	[SET_FROM] = {"Night from", ART_SLEEP, OPTS(OPT_FROM)},
	[SET_TO] = {"Night until", ART_CLOCK, OPTS(OPT_TO)},
	[SET_OFF] = {"Screen off on battery", ART_LOAF, OPTS(OPT_OFF)},
	[SET_CHARGE] = {"Battery charging", ART_BATTERY, OPTS(OPT_CHARGE)},
	[SET_TALK] = {"Talk", ART_TALK, OPTS(OPT_TALK)},
	[SET_PANDORA] = {"Pandora", ART_WAVE, OPTS(OPT_PANDORA)},
#undef OPTS
};

static int setting_value(int id)
{
	switch (id) {
	case SET_VIEW: return s_view;
	case SET_THEME: return s_set.theme;
	case SET_DIET: return s_set.diet;
	case SET_SIZE: return s_set.big;
	case SET_ROT: return s_set.rot < 0 ? -1 : 1;
	case SET_DAY: return s_set.day;
	case SET_NIGHT: return s_set.night;
	case SET_FROM: return s_set.from;
	case SET_TO: return s_set.to;
	case SET_OFF: return s_set.off_min;
	case SET_CHARGE: return s_set.charge;
	case SET_TALK: return talk_info().off ? 1 : 0;
	case SET_PANDORA: return s_set.hush;
	default: return -2;
	}
}

static void setting_async(void *arg)
{
	int id = (intptr_t)arg / 16, value = SETTING[id].opt[(intptr_t)arg % 16].value;
	int y = s_body && s_detail == DET_SETTINGS ? lv_obj_get_scroll_y(s_body) : 0;
	bool rebuilt = false;
	switch (id) {
	case SET_VIEW: rebuilt = value != (int)s_view; set_view((view_t)value); break;
	case SET_THEME:
		if (value != s_set.theme) {
			s_set.theme = value;
			theme_apply(value);
			rebuilt = true;
		}
		break;
	case SET_ROT:
		s_set.rot = value < 0 ? -1 : s_rot;
		s_forced = s_set.rot;
		break;
	case SET_DIET:
		rebuilt = value != s_set.diet;
		s_set.diet = value;
		break;
	case SET_SIZE:
		rebuilt = value != s_set.big;
		s_set.big = value;
		break;
	case SET_DAY: s_set.day = value; break;
	case SET_NIGHT: s_set.night = value; break;
	case SET_FROM: s_set.from = value; break;
	case SET_TO: s_set.to = value; break;
	case SET_OFF: s_set.off_min = value; break;
	case SET_CHARGE:
		s_set.charge = value;
		battery_set_limit(value);
		break;
	case SET_TALK: talk_set_off(value); break;
	case SET_PANDORA: s_set.hush = value; break;
	}
	settings_save();
	ESP_LOGI(TAG, "setting: %s = %s", SETTING[id].label, SETTING[id].opt[(intptr_t)arg % 16].label);
	if (rebuilt) {
		rebuild(); /* new colours or view; reopens this panel */
	} else {
		open_detail(DET_SETTINGS); /* shows the new choice */
	}
	if (s_body && s_detail == DET_SETTINGS) {
		lv_obj_scroll_to_y(s_body, y, LV_ANIM_OFF);
	}
}

/* The pressed choice is deleted when the panel is drawn again: apply it after this event */
static void setting_clicked(lv_event_t *e)
{
	if (real_touch(e)) {
		lv_async_call(setting_async, lv_event_get_user_data(e));
	}
}

static void detail_settings(void)
{
	for (int id = 0; id < SET_N; id++) {
		lv_obj_t *r = lv_obj_create(s_body);
		lv_obj_remove_style_all(r);
		lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
		lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_ver(r, 4, 0);
		lv_obj_set_style_pad_row(r, 8, 0);
		lv_obj_set_style_border_color(r, C_LINE, 0);
		lv_obj_set_style_border_width(r, 1, 0);
		lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
		passive(r);
		lv_obj_t *name = row(r, 16);
		lv_obj_set_flex_align(name, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		face_small(name, 2, SETTING[id].art);
		text(name, font_17, C_TEXT, 0, 0, SETTING[id].label);
		lv_obj_t *seg = row(r, 6);
		int cur = setting_value(id);
		for (int i = 0; i < SETTING[id].n; i++) {
			lv_obj_t *l = pill(seg, 44, NULL, DET_NONE);
			lv_obj_t *b = lv_obj_get_parent(l);
			lv_label_set_text(l, SETTING[id].opt[i].label);
			lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
			lv_obj_add_event_cb(b, setting_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)(id * 16 + i));
			if (SETTING[id].opt[i].value == cur) {
				lv_obj_set_style_bg_color(b, C_ACCENT, 0);
				lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); /* Term and Words pills have no fill of their own */
				lv_obj_set_style_border_color(b, C_ACCENT, 0);
				lv_obj_set_style_text_color(l, C_ON_ACCENT, 0);
			}
		}
	}
	const esp_app_desc_t *app = esp_app_get_description();
	char buf[96];
	snprintf(buf, sizeof buf, "%s, built %s %s", app->version, app->date, app->time);
	d_kv("Firmware", buf);
	d_text("Kept on the Tab5. Only its own touch screen changes them.", C_MUTED);
}

/* defined further down, with the text the views share */
static void weather_text(const cJSON *s, char *temp, size_t ts, char *sub, size_t ss, char *rain_out, size_t rs);
static const char *sky_english(const char *sky);
static void english_day(const char *when, char *out, size_t size);
static int spend_pct(const cJSON *f);
static void lotto_text(const cJSON *l, char *when, size_t ws, char *prize, size_t ps, char *plus, size_t pls);
static void uptime_text(const cJSON *s, char *buf, size_t size);
static const cJSON *next_meal(const cJSON **day_out);
static const char *meal_english(const char *meal);

/* ======================= bar graphs and hero headers ======================= */

/* Bar graph: up to GRAPH_MAX bars, newest on the right, empty values (< 0) as a thin line */
#define GRAPH_MAX 48
typedef struct {
	float v[GRAPH_MAX], max;
	int n;
	lv_color_t color;
} graph_t;

static void graph_draw(lv_event_t *e)
{
	lv_obj_t *o = lv_event_get_target_obj(e);
	graph_t *g = lv_obj_get_user_data(o);
	lv_area_t a;
	lv_obj_get_coords(o, &a);
	int w = lv_area_get_width(&a), h = lv_area_get_height(&a), gap = 3;
	if (g->n <= 0 || h <= 0) {
		return;
	}
	int bw = (w + gap) / g->n - gap;
	if (bw < 2) {
		bw = 2;
		gap = 1;
	}
	lv_draw_rect_dsc_t d;
	lv_draw_rect_dsc_init(&d);
	d.radius = 2;
	int x = a.x2 + 1 - g->n * (bw + gap) + gap;
	for (int i = 0; i < g->n; i++, x += bw + gap) {
		lv_area_t r = {x, a.y2 - 1, x + bw - 1, a.y2};
		d.bg_color = C_LINE;
		if (g->v[i] >= 0) {
			int bh = (int)(g->v[i] * h / g->max);
			r.y1 = a.y2 + 1 - (bh < 3 ? 3 : bh > h ? h : bh);
			d.bg_color = g->color;
		}
		lv_draw_rect(lv_event_get_layer(e), &d, &r);
	}
}

static void graph_free(lv_event_t *e)
{
	lv_free(lv_obj_get_user_data(lv_event_get_target_obj(e)));
}

static lv_obj_t *graph_create(lv_obj_t *parent, lv_color_t color, float max)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	passive(o);
	graph_t *g = lv_malloc_zeroed(sizeof *g);
	g->color = color;
	g->max = max;
	g->n = HIST_SLOTS;
	for (int i = 0; i < GRAPH_MAX; i++) g->v[i] = -1;
	lv_obj_set_user_data(o, g);
	lv_obj_add_event_cb(o, graph_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(o, graph_free, LV_EVENT_DELETE, NULL);
	return o;
}

static void graph_values(lv_obj_t *o, const float *v, int n)
{
	graph_t *g = lv_obj_get_user_data(o);
	g->n = n > GRAPH_MAX ? GRAPH_MAX : n;
	memcpy(g->v, v, g->n * sizeof v[0]);
	lv_obj_invalidate(o);
}

/* A history series in graph o, the top of the scale at the highest value shown (at least `floor`) so small changes
 * are visible. Returns that highest value. */
static float graph_set_peak(lv_obj_t *o, hist_t h, float floor)
{
	float v[HIST_SLOTS], peak = 0;
	stats_history(h, v);
	for (int i = 0; i < HIST_SLOTS; i++) {
		if (v[i] > peak) peak = v[i];
	}
	if (o) {
		graph_t *g = lv_obj_get_user_data(o);
		g->max = peak > floor ? peak : floor;
		graph_values(o, v, HIST_SLOTS);
	}
	return peak;
}

/* Hero: a card at the top of a details panel with its main figure large, a line under it, and room for
 * meters and a graph. Returns the card. */
static lv_obj_t *d_hero(const char *big, const char *unit, const char *sub, lv_color_t color)
{
	lv_obj_t *h = lv_obj_create(s_body);
	lv_obj_remove_style_all(h);
	passive(h);
	lv_obj_set_size(h, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_color(h, C_PANEL2, 0);
	lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(h, 16, 0);
	lv_obj_set_style_pad_hor(h, 24, 0);
	lv_obj_set_style_pad_ver(h, 18, 0);
	lv_obj_set_style_margin_bottom(h, 12, 0);
	lv_obj_set_flex_flow(h, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(h, 8, 0);

	lv_obj_t *r = row(h, 14);
	lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
	const lv_font_t *f = font_80;
	lv_point_t size;
	lv_text_get_size(&size, big, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	if (size.x > lv_obj_get_content_width(s_body) - 260) {
		f = font_44;
	}
	text(r, f, color, 0, 0, big);
	if (unit && *unit) {
		lv_obj_t *u = text(r, font_26, C_MUTED, 0, 0, unit);
		lv_obj_set_style_pad_bottom(u, f == font_80 ? 14 : 6, 0);
	}
	if (sub && *sub) {
		lv_obj_t *l = text(h, font_20, C_TEXT, 0, 0, sub);
		lv_obj_set_width(l, lv_pct(100));
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	}
	return h;
}

/* A labelled meter in a hero: label, bar, value */
static void d_meter(lv_obj_t *hero, const char *label, int pct, const char *value, lv_color_t color)
{
	lv_obj_t *r = row(hero, 14);
	lv_obj_set_width(r, lv_pct(100));
	lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_t *l = text(r, font_17, C_MUTED, 0, 0, label);
	lv_obj_set_width(l, 130);
	lv_obj_t *b = lv_bar_create(r);
	lv_obj_set_height(b, 14);
	lv_obj_set_flex_grow(b, 1);
	lv_bar_set_range(b, 0, 100);
	lv_bar_set_value(b, pct < 0 ? 0 : pct > 100 ? 100 : pct, LV_ANIM_OFF);
	lv_obj_set_style_bg_color(b, C_LINE, 0);
	lv_obj_set_style_bg_color(b, color, LV_PART_INDICATOR);
	lv_obj_set_style_radius(b, 7, 0);
	lv_obj_set_style_radius(b, 7, LV_PART_INDICATOR);
	passive(b);
	lv_obj_t *v = text(r, font_17, C_TEXT, 0, 0, value);
	lv_obj_set_width(v, 150);
	lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
}

/* A graph in a hero, with a caption under it */
static void d_graph(lv_obj_t *hero, const float *v, int n, float max, lv_color_t color, const char *caption)
{
	lv_obj_t *g = graph_create(hero, color, max);
	lv_obj_set_size(g, lv_pct(100), 90);
	lv_obj_set_style_margin_top(g, 6, 0);
	graph_values(g, v, n);
	text(hero, font_15, C_MUTED, 0, 0, caption);
}

/* "up 12 min", "up 3 h 05 min", "up 2 d 4 h" */
static void tab5_uptime(int64_t s, char *out, size_t size)
{
	long d = (long)(s / 86400), h = (long)(s % 86400 / 3600), m = (long)(s % 3600 / 60);
	if (d) snprintf(out, size, "up %ld d %ld h", d, h);
	else if (h) snprintf(out, size, "up %ld h %02ld min", h, m);
	else snprintf(out, size, "up %ld min", m);
}

static int pct_of(const char *s)
{
	return *s ? atoi(s) : -1; /* "87%" -> 87 */
}

/* The hero for each panel that has a main figure; the tables below stay as they were */
static void detail_hero(detail_t d)
{
	char a[128], b[200], c[96];
	const cJSON *s = doc(SRC_STATUS);
	switch (d) {
	case DET_WEATHER: {
		if (!s) return;
		char rain[24];
		weather_text(s, a, sizeof a, b, sizeof b, rain, sizeof rain);
		snprintf(c, sizeof c, "%s", sky_english(jstr(s, "weather_sky")));
		lv_obj_t *h = d_hero(a, c, b, C_ACCENT);
		const cJSON *fc = doc(SRC_FORECAST);
		int i0 = forecast_now_index(fc);
		if (i0 >= 0) {
			const cJSON *hr = cJSON_GetObjectItem(fc, "hourly");
			float v[24];
			int n = 0, hn = cJSON_GetArraySize(cJSON_GetObjectItem(hr, "time"));
			for (int i = i0; i < hn && n < 24; i++) v[n++] = arr_num(hr, "precipitation_probability", i);
			d_graph(h, v, n, 100, C_BLUE, "chance of rain, next 24 hours");
		}
		break;
	}
	case DET_PI: {
		if (!s) return;
		const cJSON *q = doc(SRC_QUICK);
		strlcpy(a, jstr(s, "containers"), sizeof a);
		a[strcspn(a, " ")] = '\0';
		char up[64];
		uptime_text(s, up, sizeof up);
		double t = jnum(s, "temp", 0);
		snprintf(b, sizeof b, "%.0f °C · %s · %s free · power %s", t, up, jstr(s, "disk_free"), jstr(s, "power"));
		int stopped = cJSON_GetArraySize(cJSON_GetObjectItem(s, "stopped"));
		lv_obj_t *h = d_hero(a, "containers running", b, stopped ? C_BAD : C_OK);
		if (q) {
			snprintf(c, sizeof c, "%.0f %%", jnum(q, "cpu", 0));
			d_meter(h, "Processor", (int)jnum(q, "cpu", 0), c, C_OK);
			snprintf(c, sizeof c, "%.0f %%", jnum(q, "mem", 0));
			d_meter(h, "Memory", (int)jnum(q, "mem", 0), c, C_ACCENT);
		}
		snprintf(c, sizeof c, "%.0f °C", t);
		d_meter(h, "Temperature", (int)(t * 100 / 85), c, t < 60 ? C_OK : t < 70 ? C_WARN : C_BAD);
		float v[HIST_SLOTS];
		stats_history(HIST_PI_CPU, v);
		d_graph(h, v, HIST_SLOTS, 100, C_OK, "processor, last 6 hours (as seen by the Tab5)");
		break;
	}
	case DET_DEVICE: {
		tab5_stats_t t = stats_tab5();
		batt_info_t bi = battery_info();
		snprintf(a, sizeof a, "%d%%", bi.percent < 0 ? 0 : bi.percent);
		const char *state = bi.state == BATT_CHARGING ? "charging" : bi.state == BATT_FULL ? "on power" : "on battery";
		char up[24];
		tab5_uptime(t.uptime_s, up, sizeof up);
		snprintf(b, sizeof b, "%d MHz · %s · Wi-Fi %d dBm", t.mhz, up, t.rssi);
		if (t.chip_c > -100) {
			snprintf(b + strlen(b), sizeof b - strlen(b), " · chip %.0f °C", t.chip_c);
		}
		lv_obj_t *h = d_hero(a, state, b, bi.percent >= 0 && bi.percent < 20 ? C_BAD : C_OK);
		if (t.cpu >= 0) {
			snprintf(c, sizeof c, "%d %%", t.cpu);
			d_meter(h, "Processor", t.cpu, c, C_OK);
		}
		snprintf(c, sizeof c, "%u KB free", t.ram_free / 1024);
		d_meter(h, "Internal RAM", (int)(t.ram_free * 100 / (512 * 1024)), c, t.ram_free < 60000 ? C_WARN : C_ACCENT);
		float v[HIST_SLOTS];
		stats_history(HIST_TAB5_BATT, v);
		d_graph(h, v, HIST_SLOTS, 100, C_OK, "battery, last 6 hours");
		break;
	}
	case DET_CLAUDE: {
		if (!s) return;
		lv_obj_t *h = d_hero(jstr(s, "claude_5h_left"), "of the session left", "", C_ACCENT);
		int sp = pct_of(jstr(s, "claude_5h_left")), wp = pct_of(jstr(s, "claude_week_left"));
		snprintf(c, sizeof c, "resets %s", jstr(s, "claude_5h_reset"));
		d_meter(h, "Session", sp, c, C_ACCENT);
		snprintf(c, sizeof c, "%s left", jstr(s, "claude_week_left"));
		d_meter(h, "Week", wp, c, wp >= 0 && wp < 20 ? C_WARN : C_OK);
		break;
	}
	case DET_BUDGET: {
		const cJSON *f = doc(SRC_FINANCE);
		if (!f) return;
		int pct = spend_pct(f);
		snprintf(b, sizeof b, "spent this month · %d%% of last month's %s · balance %s", pct, jstr(f, "last_month_out"),
		         jstr(f, "balance"));
		lv_obj_t *h = d_hero(jstr(f, "month_out"), "", b, C_ACCENT);
		snprintf(c, sizeof c, "%d %%", pct);
		d_meter(h, "Of last month", pct, c, pct > 100 ? C_WARN : C_ACCENT);
		break;
	}
	case DET_YEAR: {
		const cJSON *y = doc(SRC_YEAR), *months = cJSON_GetObjectItem(y, "months");
		if (!*jstr(y, "value")) return;
		lv_obj_t *h = d_hero(jstr(y, "value"), jstr(y, "unit"), jstr(y, "sub"), C_ACCENT);
		float v[12], peak = 1;
		int n = cJSON_GetArraySize(months);
		for (int i = 0; i < 12; i++) {
			const cJSON *it = cJSON_GetArrayItem(months, i);
			v[i] = i < n && cJSON_IsNumber(it) ? it->valuedouble : -1;
			peak = v[i] > peak ? v[i] : peak;
		}
		d_graph(h, v, 12, peak, C_ACCENT, "spending by month, January to December");
		break;
	}
	case DET_LOTTO: {
		const cJSON *l = doc(SRC_LOTTO);
		if (!l) return;
		char when[48], prize[64], plus[48];
		lotto_text(l, when, sizeof when, prize, sizeof prize, plus, sizeof plus);
		english_day(when, c, sizeof c);
		snprintf(b, sizeof b, "next Lotto %s%s%s · Eurojackpot %s", c, *plus ? " · " : "", plus, jstr(l, "next_euro"));
		d_hero(prize, "", b, C_ACCENT);
		break;
	}
	case DET_DEVICES: {
		const cJSON *dv = doc(SRC_DEVICES);
		if (!dv) return;
		strlcpy(a, jstr(dv, "count"), sizeof a);
		a[strcspn(a, " ")] = '\0';
		snprintf(b, sizeof b, "scanned %s", jstr(dv, "updated"));
		d_hero(a, "devices on the LAN", b, C_ACCENT);
		break;
	}
	case DET_PIANO: {
		int n;
		cJSON **songs = ui_songs(&n);
		snprintf(a, sizeof a, "%d", n);
		snprintf(b, sizeof b, "%s%s", n ? "newest: " : "", n ? jstr(songs[0], "title") : "No songs yet.");
		free(songs);
		d_hero(a, n == 1 ? "song" : "songs", b, C_ACCENT);
		break;
	}
	case DET_DIET: {
		const cJSON *day = NULL, *m = next_meal(&day);
		if (!m) return;
		snprintf(c, sizeof c, "%s%s%s", meal_english(jstr(m, "meal")),
		         cJSON_IsTrue(cJSON_GetObjectItem(day, "today")) ? "" : ", ",
		         cJSON_IsTrue(cJSON_GetObjectItem(day, "today")) ? "" : jstr(day, "date"));
		snprintf(b, sizeof b, "%s", *jstr(m, "name") ? jstr(m, "name") : jstr(m, "meal"));
		if (jnum(day, "kcal", 0) > 0) {
			snprintf(b + strlen(b), sizeof b - strlen(b), " · %d kcal that day", (int)jnum(day, "kcal", 0));
		}
		d_hero(jstr(m, "time"), c, b, meal_color(jstr(m, "status")));
		break;
	}
	default: break;
	}
}

static const char *const DETAIL_TITLE[] = {
	[DET_DEVICE] = "This Tab5",     [DET_SOURCES] = "Data from homepi", [DET_WEATHER] = "Weather",
	[DET_PI] = "Raspberry Pi",      [DET_CLAUDE] = "Claude",            [DET_BUDGET] = "Budget",
	[DET_PIANO] = "Piano songs",    [DET_PANDORA] = "Pandora",          [DET_LOTTO] = "Lotto",
	[DET_RECEIPTS] = "Receipts",    [DET_DEVICES] = "Devices on the LAN", [DET_DIET] = "Diet", [DET_CAMERA] = "Camera", [DET_ALERTS] = "Alerts", [DET_SETTINGS] = "Settings",
	[DET_TALK] = "Talk", [DET_YEAR] = "Year in review", [DET_GUEST] = "Guest Wi-Fi",
};

/* Pandora beside each title */
static const uint8_t DETAIL_ART[] = {
	[DET_DEVICE] = ART_TABLET, [DET_SOURCES] = ART_BOX,     [DET_WEATHER] = ART_CLOUD,     [DET_PI] = ART_RASPBERRY,
	[DET_CLAUDE] = ART_ROBOT,  [DET_BUDGET] = ART_MONEY,    [DET_PIANO] = ART_PIANO,       [DET_PANDORA] = ART_LOVE,
	[DET_LOTTO] = ART_LOTTO,   [DET_RECEIPTS] = ART_RECEIPT, [DET_DEVICES] = ART_DETECTIVE, [DET_DIET] = ART_CHEF,
	[DET_CAMERA] = ART_CAMERA, [DET_ALERTS] = ART_ALARM,    [DET_SETTINGS] = ART_GEAR,     [DET_TALK] = ART_TALK,
	[DET_YEAR] = ART_CALENDAR, [DET_GUEST] = ART_WIFI,
};

static art_t detail_art(detail_t d)
{
	return d == DET_WEATHER ? weather_art() : d == DET_CAMERA && camera_blocked() ? ART_LOCK : DETAIL_ART[d];
}

static void open_detail(detail_t d)
{
	close_detail(NULL);
	int W = lv_display_get_horizontal_resolution(s_disp), H = lv_display_get_vertical_resolution(s_disp);
	s_detail = d;

	s_overlay = lv_obj_create(lv_screen_active());
	lv_obj_remove_style_all(s_overlay);
	lv_obj_set_size(s_overlay, W, H);
	lv_obj_set_style_bg_color(s_overlay, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(s_overlay, LV_OPA_60, 0);
	lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(s_overlay, close_detail, LV_EVENT_CLICKED, NULL);

	int pw = W > H ? W - 200 : W - 60, ph = W > H ? H - 80 : H - 220;
	lv_obj_t *panel = lv_obj_create(s_overlay);
	lv_obj_remove_style_all(panel);
	lv_obj_set_size(panel, pw, ph);
	lv_obj_center(panel);
	lv_obj_set_style_bg_color(panel, C_PANEL, 0);
	lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(panel, 18, 0);
	lv_obj_set_style_border_color(panel, C_LINE, 0);
	lv_obj_set_style_border_width(panel, 1, 0);
	lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE); /* clickable: taps inside do not close it */

	lv_obj_set_pos(face_small(panel, 2, detail_art(d)), 28, 10);
	text(panel, font_26, C_TEXT, 108, 26, DETAIL_TITLE[d]);
	lv_obj_t *x = lv_obj_create(panel);
	lv_obj_remove_style_all(x);
	lv_obj_set_size(x, 64, 64);
	lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -10, 8);
	lv_obj_set_style_radius(x, 32, 0);
	lv_obj_set_style_bg_color(x, C_PANEL2, 0);
	lv_obj_set_style_bg_color(x, C_LINE, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(x, LV_OPA_COVER, 0);
	lv_obj_t *xl = text(x, font_34, C_TEXT, 0, 0, "×");
	lv_obj_center(xl);
	lv_obj_set_ext_click_area(x, 12);
	lv_obj_add_event_cb(x, close_detail, LV_EVENT_CLICKED, NULL);

	s_body = lv_obj_create(panel);
	lv_obj_remove_style_all(s_body);
	lv_obj_set_pos(s_body, 28, 82);
	lv_obj_set_size(s_body, pw - 56, ph - 100);
	lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(s_body, 2, 0);
	lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
	/* stays clickable: LVGL only scrolls objects it finds under the finger (or their parents) */

	detail_hero(d);
	switch (d) {
	case DET_DEVICE: detail_device(); break;
	case DET_SOURCES: detail_sources(); break;
	case DET_WEATHER: detail_weather(); break;
	case DET_PI: detail_pi(); break;
	case DET_CLAUDE: detail_claude(); break;
	case DET_BUDGET: detail_budget(); break;
	case DET_PIANO: detail_piano(); break;
	case DET_PANDORA: detail_pandora(); break;
	case DET_LOTTO: detail_lotto(); break;
	case DET_RECEIPTS:
		d_table(doc(SRC_RECEIPTS), RECEIPTS_KV, sizeof RECEIPTS_KV / sizeof RECEIPTS_KV[0]);
		break;
	case DET_DEVICES: detail_devices(); break;
	case DET_CAMERA: detail_camera(); break;
	case DET_ALERTS: detail_alerts(); break;
	case DET_TALK: detail_talk(); break;
	case DET_DIET: detail_diet(); break;
	case DET_SETTINGS: detail_settings(); break;
	case DET_YEAR: detail_year(); break;
	case DET_GUEST: detail_guest(); break;
	default: break;
	}
	ESP_LOGI(TAG, "opened details: %s", DETAIL_TITLE[d]);
}

/* ======================= layout ======================= */

/* ======================= text shared by the views ======================= */

/* "5 715 zł" (any spaces) -> 5715; -1 without digits. Stops at a decimal comma or the currency. */
static long whole_zloty(const char *s)
{
	long v = 0;
	bool any = false;
	for (; *s && *s != ',' && *s != '.' && !isalpha((unsigned char)*s); s++) {
		if (isdigit((unsigned char)*s)) {
			v = v * 10 + (*s - '0');
			any = true;
		}
	}
	return any ? v : -1;
}

/* weather_temp "0–3 °C (14:00: 2°)" -> temp "0–3 °C", sub "pochmurno · 14:00: 2° · rain 22%", rain "22%" */
static void weather_text(const cJSON *s, char *temp, size_t ts, char *sub, size_t ss, char *rain_out, size_t rs)
{
	char buf[96], detail[64] = "", rain[24];
	strlcpy(buf, jstr(s, "weather_temp"), sizeof buf);
	char *paren = strstr(buf, " (");
	if (paren) {
		*paren = '\0';
		strlcpy(detail, paren + 2, sizeof detail);
		char *close = strrchr(detail, ')');
		if (close) *close = '\0';
	}
	strlcpy(temp, buf, ts);
	strlcpy(rain, jstr(s, "weather_rain"), sizeof rain); /* "22%, 0.0 mm" */
	rain[strcspn(rain, ",")] = '\0';
	snprintf(sub, ss, "%s%s%s%s%s", jstr(s, "weather_sky"), *detail ? " · " : "", detail, *rain ? " · rain " : "",
	         rain);
	if (rain_out) {
		strlcpy(rain_out, rain, rs);
	}
}

/* The Pi's Polish sky words in English, for the Words view; anything else as it is */
static const char *sky_english(const char *sky)
{
	static const char *const map[][2] = {
		{"prawie bezchmurnie", "mostly clear"}, {"bezchmurnie", "clear"},
		{"częściowe zachmurzenie", "partly cloudy"}, {"pochmurno", "cloudy"},
		{"mgła", "foggy"}, {"marznąca mżawka", "freezing drizzle"},
		{"mżawka", "drizzly"}, {"marznący deszcz", "freezing rain"},
		{"przelotny deszcz", "showery"}, {"deszcz", "rainy"},
		{"ulewa", "pouring"}, {"przelotny śnieg", "snow showers"},
		{"śnieżyca", "a snowstorm"}, {"ziarna śniegu", "snow grains"},
		{"śnieg", "snowy"}, {"burza", "stormy"},
		{"zmiennie", "changeable"},
	};
	for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
		if (strcmp(sky, map[i][0]) == 0) {
			return map[i][1];
		}
	}
	return sky;
}

/* "sob 22:00" -> "Saturday 22:00" (Polish short day names from lotto.json) */
static void english_day(const char *when, char *out, size_t size)
{
	static const char *const map[][2] = {
		{"pon", "Monday"}, {"wt", "Tuesday"}, {"śr", "Wednesday"}, {"czw", "Thursday"}, {"pt", "Friday"},
		{"sob", "Saturday"}, {"nd", "Sunday"}, {"ndz", "Sunday"}, {"niedz", "Sunday"},
	};
	size_t n = strcspn(when, " ");
	for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
		if (strlen(map[i][0]) == n && strncmp(when, map[i][0], n) == 0) {
			snprintf(out, size, "%s%s", map[i][1], when + n);
			return;
		}
	}
	strlcpy(out, when, size);
}

/* The next four hours from the forecast: "18:00 2° · 19:00 1° · ..."; false without a forecast */
static bool hours_text(char *buf, size_t size)
{
	const cJSON *fc = doc(SRC_FORECAST);
	int i0 = forecast_now_index(fc);
	if (i0 < 0) {
		return false;
	}
	const cJSON *h = cJSON_GetObjectItem(fc, "hourly");
	buf[0] = '\0';
	for (int i = i0 + 1; i <= i0 + 4; i++) {
		snprintf(buf + strlen(buf), size - strlen(buf), "%s%.5s %d°", i > i0 + 1 ? " · " : "",
		         arr_str(h, "time", i) + 11, deg(arr_num(h, "temperature_2m", i)));
	}
	return true;
}

/* This month's spending as a percentage of all of last month, -1 if unknown */
static int spend_pct(const cJSON *f)
{
	long out = whole_zloty(jstr(f, "month_out")), last = whole_zloty(jstr(f, "last_month_out"));
	return last > 0 && out >= 0 ? (int)(out * 100 / last) : -1;
}

/* next_lotto "sob 22:00 · 8 mln zł (Plus 1 mln zł)" -> "sob 22:00", "8 mln zł", "Plus 1 mln zł" */
static void lotto_text(const cJSON *l, char *when, size_t ws, char *prize, size_t ps, char *plus, size_t pls)
{
	char buf[160];
	strlcpy(buf, jstr(l, "next_lotto"), sizeof buf);
	char *pr = strstr(buf, " · "), *pl = strstr(buf, " (");
	plus[0] = when[0] = '\0';
	if (pl) {
		*pl = '\0';
		pl += 2;
		pl[strcspn(pl, ")")] = '\0';
		strlcpy(plus, pl, pls);
	}
	if (pr) {
		*pr = '\0';
		strlcpy(prize, pr + strlen(" · "), ps);
		strlcpy(when, buf, ws);
	} else {
		strlcpy(prize, buf, ps);
	}
}

/* "up 2 weeks, 6 days" (status.json may add hours and minutes) */
static void uptime_text(const cJSON *s, char *buf, size_t size)
{
	snprintf(buf, size, "up %s", jstr(s, "uptime"));
	char *comma = strchr(buf, ',');
	if (comma && (comma = strchr(comma + 1, ','))) *comma = '\0';
}

static void pandora_text(const cJSON *s, char *buf, size_t size)
{
	int sent = (int)jnum(s, "sent_today", 0), rem = (int)jnum(s, "reminders", 0);
	snprintf(buf, size, "Pandora · %d sent today", sent);
	if (rem > 0) {
		snprintf(buf + strlen(buf), size - strlen(buf), " · %d reminder%s", rem, rem == 1 ? "" : "s");
	}
}

/* What is wrong with the Pi, if anything: stopped containers, power, heat */
static bool pi_trouble(char *out, size_t size)
{
	const cJSON *s = doc(SRC_STATUS);
	int stopped = cJSON_GetArraySize(cJSON_GetObjectItem(s, "stopped"));
	double t = jnum(s, "temp", 0);
	if (stopped > 0) {
		snprintf(out, size, "%d container%s stopped", stopped, stopped == 1 ? "" : "s");
	} else if (*jstr(s, "power") && strcmp(jstr(s, "power"), "OK") != 0) {
		snprintf(out, size, "power %s", jstr(s, "power"));
	} else if (t >= 70) {
		snprintf(out, size, "%.0f °C", t);
	} else {
		return false;
	}
	return true;
}

/* The next meal still to eat, today or on the next catering day (NULL if none); its day in *day_out.
 * A meal before one marked as eaten was skipped or not marked: it is not "next" any more. */
static const cJSON *next_meal(const cJSON **day_out)
{
	const cJSON *day;
	cJSON_ArrayForEach(day, cJSON_GetObjectItem(doc(SRC_DIET), "days"))
	{
		if (!cJSON_IsTrue(cJSON_GetObjectItem(day, "catering"))) {
			continue;
		}
		const cJSON *m, *next = NULL;
		cJSON_ArrayForEach(m, cJSON_GetObjectItem(day, "meals"))
		{
			if (strcmp(jstr(m, "status"), "done") == 0) {
				next = NULL;
			} else if (!next) {
				next = m;
			}
		}
		if (next) {
			*day_out = day;
			return next;
		}
	}
	return NULL;
}

/* ======================= what comes next ======================= */
/* Meals, weather, rain, sunrise and sunset, draws, soonest first: the Term view's "next" box */

typedef struct {
	time_t at;
	char what[24], detail[128];
	detail_t det;
	bool now; /* due already (a meal not marked eaten) */
} board_item_t;


/* "2026-12-18T07:24" (forecast, local time) -> time_t; 0 if it does not parse */
static time_t iso_time(const char *s)
{
	struct tm tm = {0};
	if (sscanf(s, "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5) {
		return 0;
	}
	tm.tm_year -= 1900;
	tm.tm_mon -= 1;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

/* Polish short day name ("sob") -> 0 Sunday .. 6 Saturday, -1 unknown */
static int pl_weekday(const char *s, size_t n)
{
	static const struct {
		const char *name;
		int wday;
	} map[] = {{"pon", 1}, {"wt", 2}, {"śr", 3}, {"czw", 4}, {"pt", 5}, {"sob", 6}, {"nd", 0}, {"ndz", 0}, {"niedz", 0}};
	for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
		if (strlen(map[i].name) == n && strncmp(s, map[i].name, n) == 0) {
			return map[i].wday;
		}
	}
	return -1;
}

/* "sob 22:00" -> its next time from now; 0 if it does not parse */
static time_t weekday_time(const char *when, time_t now)
{
	size_t n = strcspn(when, " ");
	int wday = pl_weekday(when, n), h, m;
	if (wday < 0 || sscanf(when + n, " %d:%d", &h, &m) != 2) {
		return 0;
	}
	struct tm tm;
	localtime_r(&now, &tm);
	tm.tm_mday += (wday - tm.tm_wday + 7) % 7;
	tm.tm_hour = h;
	tm.tm_min = m;
	tm.tm_sec = 0;
	tm.tm_isdst = -1;
	time_t t = mktime(&tm);
	if (t < now) {
		tm.tm_mday += 7;
		tm.tm_isdst = -1;
		t = mktime(&tm);
	}
	return t;
}

/* A day of diet.json ("18.12") at "18:30" -> time_t, this year or the next */
static time_t meal_time(const cJSON *day, const char *hhmm, time_t now)
{
	struct tm tm;
	localtime_r(&now, &tm);
	int d, mo, h, m;
	if (sscanf(jstr(day, "date"), "%d.%d", &d, &mo) != 2 || sscanf(hhmm, "%d:%d", &h, &m) != 2) {
		return 0;
	}
	int year = tm.tm_year + (mo < tm.tm_mon + 1 - 6 ? 1 : 0); /* January's menu seen in December */
	struct tm t = {.tm_year = year, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = m, .tm_isdst = -1};
	return mktime(&t);
}

static const char *meal_english(const char *meal)
{
	if (strcmp(meal, "Śniadanie") == 0) return "Breakfast";
	if (strcmp(meal, "II śniadanie") == 0) return "Brunch";
	if (strcmp(meal, "Obiad") == 0) return "Lunch";
	if (strcmp(meal, "Podwieczorek") == 0) return "Snack";
	if (strcmp(meal, "Kolacja") == 0) return "Dinner";
	return meal;
}

static board_item_t *board_add(board_item_t *items, int *n, int max, time_t at, const char *what, detail_t det)
{
	if (*n >= max || at == 0) {
		return NULL;
	}
	board_item_t *it = &items[(*n)++];
	memset(it, 0, sizeof *it);
	it->at = at;
	it->det = det;
	strlcpy(it->what, what, sizeof it->what);
	return it;
}

static int board_cmp(const void *a, const void *b)
{
	const board_item_t *x = a, *y = b;
	return x->at < y->at ? -1 : x->at > y->at;
}

/* Everything with a time from now on, soonest first */
static int board_collect(board_item_t *items, int max)
{
	int n = 0;
	time_t now = time(NULL);
	board_item_t *it;

	/* the next meal only: the menu is behind the Meals pill */
	const cJSON *day = NULL, *m = s_set.diet ? next_meal(&day) : NULL;
	if (m) {
		time_t at = meal_time(day, jstr(m, "time"), now);
		bool due = strcmp(jstr(m, "status"), "due") == 0;
		if ((it = board_add(items, &n, max, due && at < now ? now : at, meal_english(jstr(m, "meal")), DET_DIET))) {
			strlcpy(it->detail, *jstr(m, "name") ? jstr(m, "name") : jstr(m, "meal"), sizeof it->detail);
			it->now = due;
		}
	}

	const cJSON *fc = doc(SRC_FORECAST);
	int i0 = forecast_now_index(fc);
	if (i0 >= 0) {
		const cJSON *h = cJSON_GetObjectItem(fc, "hourly");
		int hn = cJSON_GetArraySize(cJSON_GetObjectItem(h, "time"));
		if (i0 + 1 < hn && (it = board_add(items, &n, max, iso_time(arr_str(h, "time", i0 + 1)), "Weather", DET_WEATHER))) {
			double p = arr_num(h, "precipitation_probability", i0 + 1);
			snprintf(it->detail, sizeof it->detail, "%d° · %s", deg(arr_num(h, "temperature_2m", i0 + 1)),
			         sky_english(weather_word((int)arr_num(h, "weather_code", i0 + 1))));
			if (p >= 20) {
				snprintf(it->detail + strlen(it->detail), sizeof it->detail - strlen(it->detail), " · rain %.0f%%", p);
			}
		}
		/* the next rainy spell in the coming 12 hours */
		for (int i = i0 + 1; i < i0 + 13 && i < hn; i++) {
			if (arr_num(h, "precipitation_probability", i) < 50) {
				continue;
			}
			int e = i;
			double top = 0;
			while (e < hn && arr_num(h, "precipitation_probability", e) >= 50) {
				top = fmax(top, arr_num(h, "precipitation_probability", e));
				e++;
			}
			if ((it = board_add(items, &n, max, iso_time(arr_str(h, "time", i)), "Rain", DET_WEATHER))) {
				snprintf(it->detail, sizeof it->detail, "until %.5s · up to %.0f%%",
				         e < hn ? arr_str(h, "time", e) + 11 : "later", top);
			}
			break;
		}
		/* the next sunrise and sunset */
		const cJSON *d = cJSON_GetObjectItem(fc, "daily");
		bool got_rise = false, got_set = false;
		for (int i = 0; i < cJSON_GetArraySize(cJSON_GetObjectItem(d, "sunrise")); i++) {
			time_t r = iso_time(arr_str(d, "sunrise", i)), s = iso_time(arr_str(d, "sunset", i));
			if (!got_rise && r > now && (it = board_add(items, &n, max, r, "Sunrise", DET_WEATHER))) {
				got_rise = true;
				snprintf(it->detail, sizeof it->detail, "that day %d…%d°", deg(arr_num(d, "temperature_2m_min", i)),
				         deg(arr_num(d, "temperature_2m_max", i)));
			}
			if (!got_set && s > now && (it = board_add(items, &n, max, s, "Sunset", DET_WEATHER))) {
				got_set = true;
				long day_s = r && s > r ? (long)(s - r) : 0;
				snprintf(it->detail, sizeof it->detail, "daylight %ld h %02ld min", day_s / 3600, day_s % 3600 / 60);
			}
		}
	}

	const cJSON *l = doc(SRC_LOTTO);
	if (l) {
		char when[48], prize[64], plus[48];
		lotto_text(l, when, sizeof when, prize, sizeof prize, plus, sizeof plus);
		if ((it = board_add(items, &n, max, weekday_time(when, now), "Lotto", DET_LOTTO))) {
			snprintf(it->detail, sizeof it->detail, "%s%s%s", prize, *plus ? " · " : "", plus);
		}
		char euro[96];
		strlcpy(euro, jstr(l, "next_euro"), sizeof euro); /* "pt 19:30 · 210 mln zł" */
		char *dot = strstr(euro, " · ");
		if (dot) {
			*dot = '\0';
			if ((it = board_add(items, &n, max, weekday_time(euro, now), "Eurojackpot", DET_LOTTO))) {
				strlcpy(it->detail, dot + strlen(" · "), sizeof it->detail);
			}
		}
	}
	qsort(items, n, sizeof items[0], board_cmp);
	return n;
}

/* "NOW", "IN 12 MIN", "TODAY", "TOMORROW" or the weekday */
static void board_when(const board_item_t *it, time_t now, char *out, size_t size)
{
	struct tm a, b;
	localtime_r(&it->at, &a);
	localtime_r(&now, &b);
	long mins = (long)(it->at - now) / 60;
	int days = (a.tm_year - b.tm_year) * 366 + a.tm_yday - b.tm_yday;
	if (it->now || mins <= 0) {
		strlcpy(out, "NOW", size);
	} else if (mins < 60) {
		snprintf(out, size, "IN %ld MIN", mins);
	} else if (days == 0) {
		strlcpy(out, "TODAY", size);
	} else if (days == 1) {
		strlcpy(out, "TOMORROW", size);
	} else {
		snprintf(out, size, "%.3s", DAYS[a.tm_wday]);
		for (char *p = out; *p; p++) *p = toupper((unsigned char)*p);
	}
}

/* ======================= Term view (btop style) ======================= */
/* Rounded boxes with their title in the border: pi, tab5, clock, next, home. Text in IBM Plex Mono with colour
 * by recolour codes; small bar graphs of the last 6 hours (stats.c). Lines that name something open its details. */

#define TERM_ROWS 12

/* ======================= Bento, Living room size ======================= */
/* For reading across the room: a big clock with the weather, this month's spending and the next two things
 * (weather left out: the clock tile has it). Shares ui.* with Bento so tick() keeps the clock going. */

#define BIG_NEXT 3

static struct {
	lv_obj_t *row[BIG_NEXT], *time[BIG_NEXT], *what[BIG_NEXT], *det[BIG_NEXT], *when[BIG_NEXT];
	int rows, minute;
} s_big;

static void big_clock(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_WEATHER);
	ui.clock = text(t, font_huge, C_TEXT, 14, -30, "--:--");
	int base = -30 + font_huge->line_height - font_huge->base_line; /* the clock's baseline */
	ui.date = text(t, font_34, C_MUTED, 24, base + 16, "waiting for the time…");
	int wy = h - 196;
	ui.weather_icon = text(t, font_symbols, C_ACCENT, 22, wy + 18, "");
	ui.weather_temp = text_clip(t, font_80, C_ACCENT, 96, wy, w - 116, "–");
	ui.weather_sub = text_clip(t, font_26, C_TEXT, 24, wy + 104, w - 48, "");
	ui.hours = text_clip(t, font_20, C_MUTED, 24, wy + 146, w - 48, "");
}

static void big_cat(lv_obj_t *p, int x, int y, int w, int h, int dot)
{
	lv_obj_t *t = ui.cat_box = tile(p, x, y, w, h, DET_PANDORA);
	cat_spot(t, 18, 12, w - 36, h - 24, dot, true, font_26, font_15);
}

static void big_budget(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_BUDGET);
	ui.budget_title = tile_title(t, "SPENT THIS MONTH");
	int y0 = (h - 200) / 2 + 24 > 44 ? (h - 200) / 2 + 24 : 44;
	ui.month_out = text_clip(t, font_80, C_TEXT, 20, y0, w - 40, "–");
	ui.spend_bar = bar(t, 20, y0 + 108, w - 40);
	lv_obj_set_height(ui.spend_bar, 14);
	ui.spend_pct = text_clip(t, font_26, C_MUTED, 20, y0 + 136, w - 40, "");
}

static void big_next(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_NONE);
	tile_title(t, "NEXT");
	int rh = 100;
	s_big.rows = (h - 56) / rh;
	if (s_big.rows > BIG_NEXT) s_big.rows = BIG_NEXT;
	if (s_big.rows < 1) s_big.rows = 1;
	rh = (h - 56) / s_big.rows;
	for (int i = 0; i < s_big.rows; i++) {
		lv_obj_t *r = lv_obj_create(t);
		lv_obj_remove_style_all(r);
		lv_obj_set_pos(r, 12, 48 + i * rh);
		lv_obj_set_size(r, w - 24, rh - 6);
		lv_obj_set_style_radius(r, 10, 0);
		lv_obj_set_style_bg_color(r, C_PANEL2, LV_STATE_PRESSED);
		lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
		lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
		s_big.row[i] = r;
		s_big.time[i] = text(r, font_44, C_ACCENT, 8, 2, "");
		s_big.what[i] = text_clip(r, font_26, C_TEXT, 158, 4, w - 24 - 166, "");
		s_big.det[i] = text_clip(r, font_20, C_MUTED, 158, 42, w - 24 - 166, "");
		s_big.when[i] = text_right(r, font_20, C_MUTED, 8, 8, "");
	}
}

static void big_next_fill(void)
{
	if (!s_big.row[0]) {
		return;
	}
	static board_item_t items[16]; /* static: refresh runs on the main task's small stack too */
	int n = board_collect(items, sizeof items / sizeof items[0]), k = 0;
	time_t now = time(NULL);
	for (int i = 0; i < n && k < s_big.rows; i++) {
		if (items[i].det == DET_WEATHER) {
			continue; /* the weather and rain: on the clock tile */
		}
		struct tm at;
		char t[8], when[24];
		localtime_r(&items[i].at, &at);
		snprintf(t, sizeof t, "%02d:%02d", at.tm_hour, at.tm_min);
		board_when(&items[i], now, when, sizeof when);
		set_if_changed(s_big.time[k], items[i].now ? "now" : t);
		set_if_changed(s_big.what[k], items[i].what);
		set_if_changed(s_big.det[k], items[i].detail);
		set_if_changed(s_big.when[k], when);
		lv_obj_set_style_text_color(s_big.when[k], items[i].now ? C_WARN : k == 0 ? C_ACCENT : C_MUTED, 0);
		lv_obj_remove_event_cb(s_big.row[k], tile_clicked);
		lv_obj_add_event_cb(s_big.row[k], tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)items[i].det);
		lv_obj_remove_flag(s_big.row[k], LV_OBJ_FLAG_HIDDEN);
		k++;
	}
	for (; k < s_big.rows; k++) {
		lv_obj_add_flag(s_big.row[k], LV_OBJ_FLAG_HIDDEN);
	}
	struct tm tm;
	s_big.minute = time_ok(&tm) ? tm.tm_min : -1;
}

static void big_tick(void)
{
	struct tm tm;
	if (s_big.row[0] && time_ok(&tm) && tm.tm_min != s_big.minute) {
		big_next_fill();
	}
}

static void build_bento_big(lv_obj_t *c, int cw, int ch)
{
	memset(&s_big, 0, sizeof s_big);
	int x0 = MARGIN, y0 = 18, y;
	if (ui.landscape) { /* | clock / Pandora | budget / next | */
		int avail = ch - y0 - GAP - 46 - 18;
		int lw = (cw - GAP) * 60 / 100, rw = cw - GAP - lw, rh = (avail - GAP) * 45 / 100;
		int cat = 128;
		big_clock(c, x0, y0, lw, avail - cat - GAP);
		big_cat(c, x0, y0 + avail - cat, lw, cat, 3);
		big_budget(c, x0 + lw + GAP, y0, rw, rh);
		big_next(c, x0 + lw + GAP, y0 + rh + GAP, rw, avail - rh - GAP);
		y = y0 + avail + GAP;
	} else { /* clock / Pandora / budget / next, full width */
		big_clock(c, x0, y0, cw, 420);
		y = y0 + 420 + GAP;
		big_cat(c, x0, y, cw, 170, 4);
		y += 170 + GAP;
		big_budget(c, x0, y, cw, 220);
		y += 220 + GAP;
		big_next(c, x0, y, cw, 256);
		y += 256 + GAP;
	}
	build_pills(c, x0, y, cw);
}

static void refresh_bento_big(void)
{
	char buf[160], sub[160];
	const cJSON *s = doc(SRC_STATUS);
	if (s) {
		lv_label_set_text(ui.weather_icon, weather_symbol(jstr(s, "weather_sky")));
		face_small_set(ui.weather_cat, weather_art());
		weather_text(s, buf, sizeof buf, sub, sizeof sub, NULL, 0);
		set(ui.weather_temp, buf);
		set(ui.weather_sub, sub);
	}
	if (hours_text(buf, sizeof buf)) {
		set(ui.hours, buf);
	}
	const cJSON *f = doc(SRC_FINANCE);
	if (f) {
		struct tm tm;
		if (time_ok(&tm)) {
			snprintf(buf, sizeof buf, "SPENT IN %s", MONTHS[tm.tm_mon]);
			for (char *p = buf; *p; p++) *p = toupper((unsigned char)*p);
			set(ui.budget_title, buf);
		}
		set(ui.month_out, jstr(f, "month_out"));
		int pct = spend_pct(f);
		if (pct >= 0) {
			lv_bar_set_value(ui.spend_bar, pct > 100 ? 100 : pct, LV_ANIM_OFF);
			lv_obj_set_style_bg_color(ui.spend_bar, pct > 100 ? C_WARN : C_ACCENT, LV_PART_INDICATOR);
			lv_label_set_text_fmt(ui.spend_pct, "%d%% of last month", pct);
		}
	}
	big_next_fill();
}

static struct {
	lv_obj_t *pi[4], *pi_cap, *pi_graph, *t5[4], *t5_cap, *t5_graph, /* cap: the line above a graph saying what it shows */
	     *clock, *date, *sky, *rain;
	lv_obj_t *next_head, *next[TERM_ROWS], *home[7];
	detail_t next_det[TERM_ROWS];
	int rows, cols, home_cols, pi_cols, t5_cols, minute;
	uint32_t t5_at;
} s_term;

/* "rrggbb" for recolour codes; a few rotating buffers so one printf can use several */
static const char *hx(lv_color_t c)
{
	static char buf[8][8];
	static int k;
	char *b = buf[k++ & 7];
	snprintf(b, 8, "%02x%02x%02x", c.red, c.green, c.blue);
	return b;
}

/* Append s as exactly n characters (UTF-8 aware): cut with "…" or padded with spaces. '#' is dropped (recolour). */
static void cat_pad(char *out, size_t size, const char *s, int n)
{
	size_t len = strlen(out);
	int chars = 0;
	const char *p = s;
	while (*p && chars < n) {
		const char *q = p + 1;
		while ((*q & 0xC0) == 0x80) q++;
		bool last_fits = chars == n - 1 && *q;
		if (last_fits) { /* more follows: end with an ellipsis */
			p = "…";
			q = p + strlen(p);
		}
		if (*p != '#' && len + (q - p) < size) {
			memcpy(out + len, p, q - p);
			len += q - p;
			chars++;
		}
		if (last_fits) {
			break;
		}
		p = q;
	}
	while (chars++ < n && len + 1 < size) {
		out[len++] = ' ';
	}
	out[len] = '\0';
}

/* A meter of `cells` blocks: the share filled in colour, the rest in the line colour */
static void cat_meter(char *out, size_t size, int pct, int cells, lv_color_t color)
{
	int on = pct < 0 ? 0 : (pct * cells + 50) / 100;
	if (on > cells) on = cells;
	size_t len = strlen(out);
	len += snprintf(out + len, size - len, "#%s ", hx(color));
	for (int i = 0; i < on; i++) len += snprintf(out + len, size - len, "█");
	len += snprintf(out + len, size - len, "##%s ", hx(C_LINE));
	for (int i = on; i < cells; i++) len += snprintf(out + len, size - len, "█");
	snprintf(out + len, size - len, "#");
}

/* ---- boxes and lines ---- */

/* A rounded box with its title in the top border; returns the column its lines go in */
static lv_obj_t *term_box(lv_obj_t *c, int x, int y, int w, int h, const char *title, detail_t det)
{
	lv_obj_t *b = box(c, x, y, w, h, C_BG, 14);
	lv_obj_set_style_border_color(b, C_LINE, 0);
	lv_obj_set_style_border_width(b, 2, 0);
	if (det != DET_NONE) {
		lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_style_bg_color(b, C_PANEL, LV_STATE_PRESSED);
		lv_obj_add_event_cb(b, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)det);
	}
	lv_obj_t *t = text(c, font_mono_20, C_ACCENT, x + 18, y - 11, title);
	lv_obj_set_style_bg_color(t, C_BG, 0);
	lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_hor(t, 6, 0);

	lv_obj_t *col = lv_obj_create(b);
	lv_obj_remove_style_all(col);
	passive(col);
	lv_obj_set_size(col, lv_pct(100), lv_pct(100));
	lv_obj_set_style_pad_hor(col, 16, 0);
	lv_obj_set_style_pad_top(col, 16, 0);
	lv_obj_set_style_pad_bottom(col, 12, 0);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(col, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	return col;
}

/* Characters of the Term text font (mono 20, or 32 in the Living room size) that fit in a box of width w */
static void term_cat(lv_obj_t *c, int x, int y, int w, int h, int dot, bool beside)
{
	ui.cat_box = lv_obj_get_parent(term_box(c, x, y, w, h, "pandora", DET_PANDORA));
	cat_spot(ui.cat_box, 16, 18, w - 36, h - 34, dot, beside, font_mono_20, font_mono_20);
}

static int term_cols(int w)
{
	int cw = lv_font_get_glyph_width(s_set.big ? font_mono_32 : font_mono_20, 'M', 0);
	return (w - 2 * 2 - 32) / (cw > 0 ? cw : 12);
}

static void term_row_clicked(lv_event_t *e)
{
	open_detail((detail_t)(intptr_t)lv_event_get_user_data(e));
}

/* One line of text; clickable (opening `det`) unless det is DET_NONE */
static lv_obj_t *term_line(lv_obj_t *col, const lv_font_t *font, detail_t det)
{
	lv_obj_t *l = lv_label_create(col);
	lv_obj_set_width(l, lv_pct(100));
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, C_TEXT, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
	lv_label_set_recolor(l, true);
	lv_label_set_text(l, "");
	if (det != DET_NONE) {
		lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_style_radius(l, 6, 0);
		lv_obj_set_style_bg_color(l, C_PANEL2, LV_STATE_PRESSED);
		lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_STATE_PRESSED);
		lv_obj_set_ext_click_area(l, 4);
		lv_obj_add_event_cb(l, term_row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)det);
	} else {
		passive(l);
	}
	return l;
}

/* ---- filling ---- */

/* "4 weeks, 1 day, 3 hours" -> "4w 1d" (the two largest parts) */
static void short_uptime(const char *up, char *out, size_t size)
{
	int n = 0, parts = 0;
	char unit[16];
	const char *p = up;
	strlcpy(out, "up", size);
	while (parts < 2 && sscanf(p, " %d %15[a-z]", &n, unit) == 2) {
		snprintf(out + strlen(out), size - strlen(out), " %d%c", n, unit[0]);
		parts++;
		p = strchr(p, ',');
		if (!p) break;
		p++;
	}
	if (!parts) snprintf(out, size, "up %s", up);
}

static void term_fill_tab5(void)
{
	if (!s_term.t5[1]) { /* the battery line: in both sizes */
		return;
	}
	tab5_stats_t t = stats_tab5();
	batt_info_t b = battery_info();
	static char buf[256], up[24]; /* static: keep the stack small (ui_init runs on the main task) */
	tab5_uptime(t.uptime_s, up, sizeof up);
	if (t.chip_c > -100) {
		snprintf(buf, sizeof buf, "%d MHz · %.0f°C · %s", t.mhz, t.chip_c, up);
	} else {
		snprintf(buf, sizeof buf, "%d MHz · %s", t.mhz, up);
	}
	set_if_changed(s_term.t5[0], buf);

	const char *how = b.state == BATT_CHARGING ? "charging" : b.state == BATT_FULL ? "on power" : "";
	char left[32] = "";
	bool narrow = s_term.t5_cols < 30;
	if (b.state == BATT_DISCHARGING && b.minutes > 0) {
		snprintf(left, sizeof left, narrow ? "%dh%02dm left" : "%d h %02d min left", b.minutes / 60, b.minutes % 60);
	}
	snprintf(buf, sizeof buf, "%s #%s %3d%%# %s", s_set.big ? "tab5" : "bat ", hx(b.percent < 20 ? C_BAD : C_OK),
	         b.percent < 0 ? 0 : b.percent, *how ? how : left);
	set_if_changed(s_term.t5[1], buf);

	/* the graph's caption: processor now, the bars its last 36 minutes */
	char cpu[16] = "--";
	if (t.cpu >= 0) snprintf(cpu, sizeof cpu, "%d%%", t.cpu);
	snprintf(buf, sizeof buf, "cpu  #%s %s# #%s · last 36 min#", hx(t.cpu < 70 ? C_ACCENT : t.cpu < 90 ? C_WARN : C_BAD),
	         cpu, hx(C_MUTED));
	set_if_changed(s_term.t5_cap, buf);

	snprintf(buf, sizeof buf, narrow ? "ram  #%s %uK# · %d dBm" : "ram  #%s %uK# free · wifi %d",
	         hx(t.ram_free < 60000 ? C_WARN : C_ACCENT), t.ram_free / 1024, t.rssi);
	set_if_changed(s_term.t5[3], buf);
	graph_set_peak(s_term.t5_graph, HIST_TAB5_CPU, 10);
	s_term.t5_at = lv_tick_get();
}

static void term_fill_devices(void);
static void term_fill_last_tx(void);

static void term_fill(void)
{
	if (!s_term.clock) {
		return;
	}
	static char buf[320], a[96], b[160], rain[48]; /* static: keep the stack small */
	rain[0] = '\0';
	struct tm tm;
	time_t now = time(NULL);
	if (time_ok(&tm)) {
		lv_label_set_text_fmt(s_term.clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
		lv_label_set_text_fmt(s_term.date, "%.3s %d %.3s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
		s_term.minute = tm.tm_min;
	}

	const cJSON *s = doc(SRC_STATUS), *q = doc(SRC_QUICK);
	if (s) {
		weather_text(s, a, sizeof a, b, sizeof b, rain, sizeof rain);
		const char *sky = sky_english(jstr(s, "weather_sky"));
		snprintf(buf, sizeof buf, "%s %s", a, sky);
		set_if_changed(s_term.sky, buf);
		if (*rain) snprintf(buf, sizeof buf, "#%s rain %s#", hx(C_BLUE), rain);
		else snprintf(buf, sizeof buf, "#%s %s#", hx(C_MUTED), jstr(s, "weather_wind"));
		set_if_changed(s_term.rain, buf);

		/* pi: containers, temperature, uptime */
		char cont[32], up[64];
		strlcpy(cont, jstr(s, "containers"), sizeof cont);
		cont[strcspn(cont, " ")] = '\0';
		short_uptime(jstr(s, "uptime"), up, sizeof up);
		double t = jnum(s, "temp", 0);
		int stopped = cJSON_GetArraySize(cJSON_GetObjectItem(s, "stopped"));
		if (s_set.big) { /* no room for the uptime */
			snprintf(buf, sizeof buf, "pi   #%s %s# up · #%s %.0f°C#", hx(stopped ? C_BAD : C_OK), cont,
			         hx(t < 60 ? C_TEXT : t < 70 ? C_WARN : C_BAD), t);
		} else {
			snprintf(buf, sizeof buf, "#%s %s# up · #%s %.0f°C# · %s", hx(stopped ? C_BAD : C_OK), cont,
			         hx(t < 60 ? C_TEXT : t < 70 ? C_WARN : C_BAD), t, up);
		}
		set_if_changed(s_term.pi[0], buf);
		snprintf(buf, sizeof buf, "disk #%s %s free#", hx(C_MUTED), jstr(s, "disk_free"));
		set_if_changed(s_term.pi[3], buf);
	}
	if (q) {
		int cpu = (int)jnum(q, "cpu", 0), mem = (int)jnum(q, "mem", 0);
		int cells = s_term.pi_cols - 9 > 4 ? s_term.pi_cols - 9 : 4;
		snprintf(buf, sizeof buf, "cpu %3d%%", cpu);
		cat_meter(buf, sizeof buf, cpu, cells, cpu < 70 ? C_OK : cpu < 90 ? C_WARN : C_BAD);
		set_if_changed(s_term.pi[1], buf);
		snprintf(buf, sizeof buf, "mem %3d%%", mem);
		cat_meter(buf, sizeof buf, mem, cells, mem < 80 ? C_ACCENT : C_WARN);
		set_if_changed(s_term.pi[2], buf);
	}
	/* the graph's caption: internet latency now, the bars its minutes over the last 36 minutes (empty = no answer) */
	graph_set_peak(s_term.pi_graph, HIST_INTERNET, 10);
	char ms[16], extra[24];
	if (s_inet_ms >= 0) snprintf(ms, sizeof ms, "%.*f ms", s_inet_ms < 10 ? 1 : 0, s_inet_ms);
	else strlcpy(ms, s_inet_loss >= 100 ? "offline" : "--", sizeof ms);
	if (s_inet_loss > 0 && s_inet_loss < 100) snprintf(extra, sizeof extra, "%.0f%% lost", s_inet_loss);
	else strlcpy(extra, "ping", sizeof extra);
	int plain = 9 + (int)strlen(ms) + 1 + (int)strlen(extra); /* "internet 6.2 ms ping", without colour codes */
	snprintf(buf, sizeof buf, "internet #%s %s# #%s %s#", hx(s_inet_ms >= 0 ? ms_color(s_inet_ms) : C_BAD), ms,
	         hx(s_inet_loss > 0 ? C_WARN : C_MUTED), extra);
	if (plain + 9 <= s_term.pi_cols) { /* room for the time span */
		snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " #%s · 36 min#", hx(C_MUTED));
	}
	set_if_changed(s_term.pi_cap, buf);
	term_fill_tab5();

	/* next: the Board's list, in columns */
	static board_item_t items[16];
	int n = board_collect(items, sizeof items / sizeof items[0]);
	bool narrow = s_term.cols < 45; /* no room for the detail column: time, what, when */
	int dw = narrow ? 0 : s_term.cols - 32 > 8 ? s_term.cols - 32 : 8;
	buf[0] = '\0';
	cat_pad(buf, sizeof buf, " time   what         ", 22);
	if (!narrow) cat_pad(buf, sizeof buf, "detail", dw + 1);
	strlcat(buf, "when", sizeof buf);
	snprintf(b, sizeof b, "#%s %s#", hx(C_MUTED), buf);
	set_if_changed(s_term.next_head, b);
	for (int i = 0; i < s_term.rows; i++) {
		if (i >= n) {
			lv_obj_add_flag(s_term.next[i], LV_OBJ_FLAG_HIDDEN);
			continue;
		}
		lv_obj_remove_flag(s_term.next[i], LV_OBJ_FLAG_HIDDEN);
		struct tm at;
		localtime_r(&items[i].at, &at);
		static char t[8], when[24], what[64], det[200];
		what[0] = det[0] = '\0';
		snprintf(t, sizeof t, "%02d:%02d", at.tm_hour, at.tm_min);
		board_when(&items[i], now, when, sizeof when);
		cat_pad(what, sizeof what, items[i].what, 12);
		if (!narrow) cat_pad(det, sizeof det, items[i].detail, dw);
		lv_color_t wc = items[i].now ? C_WARN : i == 0 ? C_ACCENT : C_MUTED;
		if (narrow) {
			snprintf(buf, sizeof buf, " #%s %s#  %s #%s %s#", hx(C_ACCENT), items[i].now ? "now  " : t, what, hx(wc), when);
		} else {
			snprintf(buf, sizeof buf, " #%s %s#  %s #%s %s# #%s %s#", hx(C_ACCENT), items[i].now ? "now  " : t, what,
			         hx(i == 0 ? C_TEXT : C_MUTED), det, hx(wc), when);
		}
		set_if_changed(s_term.next[i], buf);
		lv_obj_set_style_text_color(s_term.next[i], C_TEXT, 0);
		lv_obj_remove_event_cb(s_term.next[i], term_row_clicked);
		lv_obj_add_event_cb(s_term.next[i], term_row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)items[i].det);
	}

	/* home: money first, then the rest of homepi */
	const cJSON *f = doc(SRC_FINANCE);
	int pct = f ? spend_pct(f) : -1;
	snprintf(buf, sizeof buf, "spent #%s %s#", hx(C_ACCENT), f ? jstr(f, "month_out") : "--");
	set_if_changed(s_term.home[0], buf);
	buf[0] = '\0';
	cat_meter(buf, sizeof buf, pct, s_term.home_cols - 6 > 4 ? s_term.home_cols - 6 : 4, pct > 100 ? C_WARN : C_ACCENT);
	snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " %d%%", pct < 0 ? 0 : pct);
	set_if_changed(s_term.home[1], buf);
	snprintf(buf, sizeof buf, "#%s of last month#", hx(C_MUTED));
	set_if_changed(s_term.home[2], buf);
	if (s) {
		int sent = (int)jnum(s, "sent_today", 0);
		const char *bot = jstr(s, "bot");
		bool ok = !*bot || strcasecmp(bot, "OK") == 0 || strcmp(bot, "active") == 0 || strstr(bot, "run");
		snprintf(buf, sizeof buf, "pandora #%s %s# · %d sent", hx(ok ? C_OK : C_WARN), *bot ? bot : "ok", sent);
		set_if_changed(s_term.home[3], buf);
		snprintf(buf, sizeof buf, "claude  %s / %s", jstr(s, "claude_5h_left"), jstr(s, "claude_week_left"));
		set_if_changed(s_term.home[6], buf);
	}
	term_fill_devices();
	term_fill_last_tx();
}

/* ---- home box lines that change during the day ---- */

/* Append s cut to n characters (UTF-8 aware, "…" when cut), without padding */
static void cat_cut(char *out, size_t size, const char *s, int n)
{
	size_t start = strlen(out);
	cat_pad(out, size, s, n);
	size_t len = strlen(out);
	while (len > start && out[len - 1] == ' ') out[--len] = '\0';
}

static int u8_chars(const char *s)
{
	int n = 0;
	for (; *s; s++) n += (*s & 0xC0) != 0x80;
	return n;
}

/* "17:40" today, "Mon 17:40" within a week, else "21 Dec" */
static void when_text(time_t ts, char *out, size_t size)
{
	struct tm at, now;
	time_t t = time(NULL);
	localtime_r(&ts, &at);
	localtime_r(&t, &now);
	if (at.tm_yday == now.tm_yday && at.tm_year == now.tm_year) snprintf(out, size, "%02d:%02d", at.tm_hour, at.tm_min);
	else if (t - ts < 6 * 86400) snprintf(out, size, "%.3s %02d:%02d", DAYS[at.tm_wday], at.tm_hour, at.tm_min);
	else snprintf(out, size, "%d %.3s", at.tm_mday, MONTHS[at.tm_mon]);
}

/* "lan 10 · Phone left 17:40": devices online and the latest arrival or departure */
static void term_fill_devices(void)
{
	static char buf[160];
	const cJSON *dv = doc(SRC_DEVICES);
	snprintf(buf, sizeof buf, "lan  #%s %s#", hx(C_ACCENT), dv ? jstr(dv, "count") : "--");
	const cJSON *e = dv ? cJSON_GetArrayItem(cJSON_GetObjectItem(dv, "events"), 0) : NULL;
	if (e) {
		bool left = !strcmp(jstr(e, "event"), "left");
		char when[16], tail[32];
		when_text((time_t)jnum(e, "ts", 0), when, sizeof when);
		snprintf(tail, sizeof tail, " %s %s", left ? "left" : "came", when);
		const char *name = jstr(e, "name");
		while (*name == ' ') name++; /* the "new" emoji is stripped, its space stays */
		int room = s_term.home_cols - (5 + u8_chars(jstr(dv, "count")) + 3) - u8_chars(tail);
		if (room >= 4) {
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " · #%s ", hx(left ? C_MUTED : C_TEXT));
			cat_cut(buf, sizeof buf, name, room);
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "%s#", tail);
		}
	}
	set_if_changed(s_term.home[4], buf);
}

/* "last Shop -45 zł · Mon": the newest bank transaction, after the morning bank sync */
static void term_fill_last_tx(void)
{
	static char buf[200];
	const cJSON *f = doc(SRC_FINANCE);
	const char *payee = f ? jstr(f, "last_tx_payee") : "";
	if (!*payee) {
		snprintf(buf, sizeof buf, "last #%s --#", hx(C_MUTED));
		set_if_changed(s_term.home[5], buf);
		return;
	}
	const char *amount = jstr(f, "last_tx_amount"), *date = jstr(f, "last_tx_date");
	char when[16] = "";
	struct tm d = {0}, now;
	time_t t = time(NULL);
	localtime_r(&t, &now);
	if (sscanf(date, "%d-%d-%d", &d.tm_year, &d.tm_mon, &d.tm_mday) == 3) {
		d.tm_year -= 1900;
		d.tm_mon -= 1;
		d.tm_hour = 12;
		int days = (int)((mktime(&now) - mktime(&d) + 12 * 3600) / 86400);
		if (days <= 0) strlcpy(when, "today", sizeof when);
		else if (days < 7) snprintf(when, sizeof when, "%.3s", DAYS[(now.tm_wday - days % 7 + 7) % 7]);
		else snprintf(when, sizeof when, "%d %.3s", d.tm_mday, MONTHS[d.tm_mon]);
	}
	bool in = amount[0] != '-' && strncmp(amount, "−", strlen("−")) != 0;
	/* the payee gets what is left; the day only while the payee keeps 8 characters */
	int room = s_term.home_cols - 5 - 1 - u8_chars(amount);
	bool show_when = *when && room - 3 - u8_chars(when) >= 8;
	if (show_when) room -= 3 + u8_chars(when);
	snprintf(buf, sizeof buf, "last ");
	cat_cut(buf, sizeof buf, payee, room > 4 ? room : 4);
	snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " #%s %s#", hx(in ? C_OK : C_ACCENT), amount);
	if (show_when) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " #%s · %s#", hx(C_MUTED), when);
	set_if_changed(s_term.home[5], buf);
}

/* From tick(): the clock and "IN 12 MIN" each minute, the Tab5's numbers every 10 s */
static void term_tick(void)
{
	struct tm tm;
	if (!s_term.clock) {
		return;
	}
	if (time_ok(&tm) && tm.tm_min != s_term.minute) {
		term_fill();
	} else if (lv_tick_elaps(s_term.t5_at) > 10000) {
		term_fill_tab5();
	}
}

static void term_fill_async(void *arg)
{
	term_fill();
}

/* Living room size: the clock large, one status box (Pi, Tab5, money) and the next few things, in mono 32 */
static void build_term_big(lv_obj_t *c, int cw, int ch)
{
	const int G = 18, x0 = MARGIN, y0 = 20;
	int pills = ui.landscape ? 40 + 16 : 3 * 40 + 2 * 6 + 16;
	int avail = ch - y0 - pills - G;
	int cx, cy, cwid, chh, sx, sy, sw, sh, nx, ny, nw, nh, kx, ky, kw, kh; /* k: Pandora */
	if (ui.landscape) { /* | clock | status / next | pandora | */
		int r1 = avail * 58 / 100, l = (cw - G) * 55 / 100;
		cx = x0, cy = y0, cwid = l, chh = r1;
		sx = x0 + l + G, sy = y0, sw = cw - l - G, sh = r1;
		nx = x0, ny = y0 + r1 + G, nw = l, nh = avail - r1 - G;
		kx = sx, ky = ny, kw = sw, kh = nh;
	} else { /* clock / status / pandora / next */
		int r1 = 330, r2 = 250, r3 = 176;
		cx = x0, cy = y0, cwid = cw, chh = r1;
		sx = x0, sy = y0 + r1 + G, sw = cw, sh = r2;
		kx = x0, ky = sy + r2 + G, kw = cw, kh = r3;
		nx = x0, ny = ky + r3 + G, nw = cw, nh = avail - r1 - r2 - r3 - 3 * G;
	}
	lv_obj_t *b = term_box(c, cx, cy, cwid, chh, "clock", DET_WEATHER);
	s_term.clock = term_line(b, font_mono_112, DET_NONE);
	lv_obj_set_style_text_color(s_term.clock, C_ACCENT, 0);
	lv_label_set_text(s_term.clock, "--:--");
	s_term.date = term_line(b, font_mono_32, DET_NONE);
	lv_obj_set_style_text_color(s_term.date, C_MUTED, 0);
	s_term.sky = term_line(b, font_mono_32, DET_NONE);
	s_term.rain = term_line(b, font_mono_32, DET_NONE);

	b = term_box(c, sx, sy, sw, sh, "status", DET_NONE);
	s_term.t5_cols = s_term.home_cols = term_cols(sw);
	s_term.pi[0] = term_line(b, font_mono_32, DET_PI);
	s_term.t5[1] = term_line(b, font_mono_32, DET_DEVICE);
	s_term.home[0] = term_line(b, font_mono_32, DET_BUDGET);
	s_term.home[1] = term_line(b, font_mono_32, DET_BUDGET);

	term_cat(c, kx, ky, kw, kh, 4, true);

	b = term_box(c, nx, ny, nw, nh, "next", DET_NONE);
	s_term.cols = term_cols(nw);
	int line_h = lv_font_get_line_height(font_mono_32) + 6;
	s_term.rows = (nh - 28) / line_h;
	if (s_term.rows > TERM_ROWS) s_term.rows = TERM_ROWS;
	for (int i = 0; i < s_term.rows; i++) {
		s_term.next[i] = term_line(b, font_mono_32, DET_WEATHER);
		lv_obj_add_flag(s_term.next[i], LV_OBJ_FLAG_HIDDEN);
	}
	lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_row(b, 6, 0);

	build_pills(c, x0, 0, cw);
	lv_async_call(term_fill_async, NULL);
}

static void build_term(lv_obj_t *c, int cw, int ch)
{
	fonts_mono_init();
	memset(&s_term, 0, sizeof s_term);
	s_term.minute = -1;
	if (s_set.big) {
		lv_obj_set_style_pad_bottom(s_content, 0, 0);
		build_term_big(c, cw, ch);
		return;
	}
	const int G = 18, x0 = MARGIN, y0 = 20;
	lv_obj_set_style_pad_bottom(s_content, 0, 0); /* the status bar sits on the bottom edge */
	int pills = ui.landscape ? 40 + 16 : 3 * 40 + 2 * 6 + 16; /* the bar: 1 line, or up to 3 in portrait */
	int avail = ch - y0 - pills - G; /* the boxes' height, from y0 to a gap above the bar */
	int px, py, pw, ph, tx, ty, tw, th, cx, cy, cwid, chh, nx, ny, nw, nh, hx0, hy, hw, hh, kx, ky, kw, kh; /* k: Pandora */
	if (ui.landscape) { /* | pi | tab5 | clock /  | next | pandora | home | */
		int w = cw - 2 * G, c1 = w * 115 / 295, c2 = w * 100 / 295, c3 = w - c1 - c2;
		int r1 = (avail - G) * 45 / 100, r2 = avail - G - r1;
		px = x0, py = y0, pw = c1, ph = r1;
		tx = x0 + c1 + G, ty = y0, tw = c2, th = r1;
		cx = tx + c2 + G, cy = y0, cwid = c3, chh = r1;
		nx = x0, ny = y0 + r1 + G, nw = 580, nh = r2; /* 580: just wide enough for the detail column */
		kx = x0 + nw + G, ky = ny, kw = c1 + c2 - nw, kh = r2;
		hx0 = cx, hy = ny, hw = c3, hh = r2;
	} else { /* clock | home / pi | tab5 / pandora / next */
		int w = cw - G, l = w * 45 / 100, r = w - l;
		int r1 = avail * 24 / 100, r2 = avail * 26 / 100, r3 = avail - r1 - r2 - 2 * G;
		cx = x0, cy = y0, cwid = l, chh = r1;
		hx0 = x0 + l + G, hy = y0, hw = r, hh = r1;
		px = x0, py = y0 + r1 + G, pw = w / 2, ph = r2;
		tx = x0 + w / 2 + G, ty = py, tw = w - w / 2, th = r2;
		kx = x0, ky = py + r2 + G, kw = cw, kh = 190;
		nx = x0, ny = ky + kh + G, nw = cw, nh = r3 - kh - G;
	}

	lv_obj_t *b = term_box(c, px, py, pw, ph, "pi", DET_PI);
	s_term.pi_cols = term_cols(pw);
	s_term.pi[0] = term_line(b, font_mono_20, DET_NONE);
	s_term.pi_cap = term_line(b, font_mono_20, DET_NONE);
	s_term.pi_graph = graph_create(b, C_OK, 100);
	lv_obj_set_width(s_term.pi_graph, lv_pct(100));
	lv_obj_set_flex_grow(s_term.pi_graph, 1);
	lv_obj_set_style_margin_ver(s_term.pi_graph, 8, 0);
	for (int i = 1; i < 4; i++) s_term.pi[i] = term_line(b, font_mono_20, DET_NONE);

	b = term_box(c, tx, ty, tw, th, "tab5", DET_DEVICE);
	s_term.t5_cols = term_cols(tw);
	s_term.t5[0] = term_line(b, font_mono_20, DET_NONE);
	s_term.t5_cap = term_line(b, font_mono_20, DET_NONE);
	s_term.t5_graph = graph_create(b, C_OK, 100);
	lv_obj_set_width(s_term.t5_graph, lv_pct(100));
	lv_obj_set_flex_grow(s_term.t5_graph, 1);
	lv_obj_set_style_margin_ver(s_term.t5_graph, 8, 0);
	s_term.t5[1] = term_line(b, font_mono_20, DET_NONE); /* battery; [2] unused: the processor is in the caption */
	s_term.t5[3] = term_line(b, font_mono_20, DET_NONE);

	b = term_box(c, cx, cy, cwid, chh, "clock", DET_WEATHER);
	s_term.clock = term_line(b, font_mono_64, DET_NONE);
	lv_obj_set_style_text_color(s_term.clock, C_ACCENT, 0);
	lv_label_set_text(s_term.clock, "--:--");
	s_term.date = term_line(b, font_mono_20, DET_NONE);
	lv_obj_set_style_text_color(s_term.date, C_MUTED, 0);
	s_term.sky = term_line(b, font_mono_20, DET_NONE);
	s_term.rain = term_line(b, font_mono_20, DET_NONE);

	term_cat(c, kx, ky, kw, kh, 4, !ui.landscape);

	b = term_box(c, nx, ny, nw, nh, "next", DET_NONE);
	s_term.cols = term_cols(nw);
	s_term.next_head = term_line(b, font_mono_20, DET_NONE);
	int line_h = lv_font_get_line_height(font_mono_20) + 4;
	s_term.rows = (nh - 28 - line_h) / line_h;
	if (s_term.rows > TERM_ROWS) s_term.rows = TERM_ROWS;
	for (int i = 0; i < s_term.rows; i++) {
		s_term.next[i] = term_line(b, font_mono_20, DET_WEATHER);
		lv_obj_add_flag(s_term.next[i], LV_OBJ_FLAG_HIDDEN);
	}
	lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_row(b, 4, 0);

	b = term_box(c, hx0, hy, hw, hh, "home", DET_BUDGET);
	s_term.home_cols = term_cols(hw);
	static const detail_t HOME_DET[7] = {DET_BUDGET, DET_BUDGET, DET_BUDGET, DET_PANDORA, DET_DEVICES, DET_BUDGET, DET_CLAUDE};
	for (int i = 0; i < 7; i++) {
		s_term.home[i] = term_line(b, font_mono_20, HOME_DET[i]);
	}

	build_pills(c, x0, 0, cw); /* aligned to the bottom edge */
	lv_async_call(term_fill_async, NULL); /* on the LVGL task: build() also runs on the small main stack */
}

/* ======================= Words view ======================= */
/* The dashboard as a few sentences in big type; the amber (and green or red) parts open their details. One span
 * group holds it all (cheap on internal memory), rebuilt on new data and every minute. */

#define WORDS_MAX 16 /* tappable parts */

static struct {
	lv_obj_t *box, *group;
	lv_span_t *span[WORDS_MAX], *last;
	detail_t det[WORDS_MAX];
	char last_text[200];
	int n, w, h, minute;
} s_words;

static void words_clicked(lv_event_t *e)
{
	lv_point_t p;
	lv_indev_get_point(lv_indev_active(), &p);
	lv_span_t *sp = lv_spangroup_get_span_by_point(s_words.group, &p);
	for (int i = 0; sp && i < s_words.n; i++) {
		if (s_words.span[i] == sp) {
			open_detail(s_words.det[i]);
			return;
		}
	}
}

/* Plain text with DET_NONE, otherwise tappable. The text may break into lines between parts: a part's leading
 * space goes to the end of the part before, so no line starts with a space. */
static void words_add(const char *t, lv_color_t color, detail_t d)
{
	if (*t == ' ' && s_words.last) {
		strlcat(s_words.last_text, " ", sizeof s_words.last_text);
		lv_span_set_text(s_words.last, s_words.last_text);
		t++;
	}
	if (!*t) {
		return;
	}
	/* a number keeps its unit on the same line ("1–5 °C", "8 mln zł"): no-break space after a digit */
	char buf[sizeof s_words.last_text];
	size_t o = 0;
	for (const char *c = t; *c && o + 3 < sizeof buf; c++) {
		if (*c == ' ' && c > t && isdigit((unsigned char)c[-1]) && c[1]) {
			buf[o++] = (char)0xC2;
			buf[o++] = (char)0xA0;
		} else {
			buf[o++] = *c;
		}
	}
	buf[o] = '\0';
	lv_span_t *sp = lv_spangroup_add_span(s_words.group);
	lv_span_set_text(sp, buf);
	lv_style_set_text_color(lv_span_get_style(sp), color);
	s_words.last = sp;
	strlcpy(s_words.last_text, buf, sizeof s_words.last_text);
	if (d != DET_NONE && s_words.n < WORDS_MAX) {
		s_words.span[s_words.n] = sp;
		s_words.det[s_words.n++] = d;
	}
}

/* A tappable part with the punctuation after it, so a line never starts with "," or "." */
static void words_part(const char *t, const char *punct, lv_color_t color, detail_t d)
{
	char buf[200];
	snprintf(buf, sizeof buf, "%s%s", t, punct);
	words_add(buf, color, d);
}

/* Plain parts start with a space or follow one: the text breaks only between words (see words_add) */
static void words_write(void)
{
	char a[160], b[200];
	struct tm tm;
	const cJSON *s = doc(SRC_STATUS), *f = doc(SRC_FINANCE), *l = doc(SRC_LOTTO), *dv = doc(SRC_DEVICES);
	if (time_ok(&tm)) {
		words_add("It's ", C_TEXT, DET_NONE);
		snprintf(a, sizeof a, "%02d:%02d", tm.tm_hour, tm.tm_min);
		words_add(a, C_ACCENT, DET_DEVICE); /* like the clock tile once did: the Tab5's own details */
		if (s_set.big) { /* Living room size: the weekday only, and fewer sentences below */
			snprintf(b, sizeof b, " on %s. ", DAYS[tm.tm_wday]);
		} else {
			snprintf(b, sizeof b, " on %s, %d %s. ", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
		}
		words_add(b, C_TEXT, DET_NONE);
	}
	bool offline = pi_state() == PI_OFFLINE, old = offline || (s_docs && s_docs->saved[SRC_STATUS]);
	if (offline) {
		char age[16];
		data_age(SRC_STATUS, age, sizeof age);
		words_part("homepi is offline", *age ? "," : ".", C_BAD, DET_SOURCES);
		if (*age) {
			snprintf(b, sizeof b, " so this is from %s. ", age);
			words_add(b, C_TEXT, DET_NONE);
		} else {
			words_add(" ", C_TEXT, DET_NONE);
		}
	}
	if (s && *jstr(s, "weather_temp")) {
		char temp[48], sub[160], rain[24];
		weather_text(s, temp, sizeof temp, sub, sizeof sub, rain, sizeof rain);
		const char *sky = sky_english(jstr(s, "weather_sky"));
		words_add("Outside it's ", C_TEXT, DET_NONE);
		snprintf(a, sizeof a, "%s%s%s", temp, *sky ? " and " : "", sky);
		words_part(a, *rain ? "," : ".", C_ACCENT, DET_WEATHER);
		if (*rain) {
			words_add(" with a ", C_TEXT, DET_NONE);
			snprintf(a, sizeof a, "%s chance of rain", rain);
			words_part(a, ".", C_ACCENT, DET_WEATHER);
		}
		words_add(" ", C_TEXT, DET_NONE);
	}
	if (f && *jstr(f, "month_out")) {
		int pct = spend_pct(f);
		words_add("You've spent ", C_TEXT, DET_NONE);
		words_part(jstr(f, "month_out"), "", C_ACCENT, DET_BUDGET);
		if (pct >= 0) {
			words_add(" this month, ", C_TEXT, DET_NONE);
			snprintf(a, sizeof a, "%d%% of last month", pct);
			words_part(a, ".", C_ACCENT, DET_BUDGET);
			words_add(" ", C_TEXT, DET_NONE);
		} else {
			words_add(" this month. ", C_TEXT, DET_NONE);
		}
	}
	if (s_set.big) { /* only a Pi in trouble after the money */
		char why[64];
		if (s && !old && pi_trouble(why, sizeof why)) {
			words_add("The Pi needs a look: ", C_TEXT, DET_NONE);
			words_part(why, ".", C_BAD, DET_PI);
		}
		return;
	}
	if (l && *jstr(l, "next_lotto")) {
		char when[48], prize[64], plus[48], day[64];
		lotto_text(l, when, sizeof when, prize, sizeof prize, plus, sizeof plus);
		english_day(when, day, sizeof day);
		if (*day) {
			words_add("The next Lotto, ", C_TEXT, DET_NONE);
			words_part(day, ",", C_ACCENT, DET_LOTTO);
			words_add(" is worth ", C_TEXT, DET_NONE);
		} else {
			words_add("The next Lotto is worth ", C_TEXT, DET_NONE);
		}
		words_part(prize, ".", C_ACCENT, DET_LOTTO);
		words_add(" ", C_TEXT, DET_NONE);
	}
	if (s && !old) { /* old news about the Pi and who is home says nothing */
		char why[64];
		bool bad = pi_trouble(why, sizeof why);
		words_add(bad ? "The Pi needs a look: " : "The Pi is ", C_TEXT, DET_NONE);
		words_part(bad ? why : "fine", dv ? "" : ".", bad ? C_BAD : C_OK, DET_PI);
		if (dv) {
			words_add(" and ", C_TEXT, DET_NONE);
			snprintf(a, sizeof a, "%s devices", jstr(dv, "count"));
			words_add(a, C_ACCENT, DET_DEVICES);
			words_add(" are online.", C_TEXT, DET_NONE);
		}
		words_add(" ", C_TEXT, DET_NONE);
		int sent = (int)jnum(s, "sent_today", 0), rem = (int)jnum(s, "reminders", 0);
		if (sent > 0 || rem > 0) {
			words_add("Pandora sent ", C_TEXT, DET_NONE);
			snprintf(a, sizeof a, "%d message%s", sent, sent == 1 ? "" : "s");
			words_add(a, C_ACCENT, DET_PANDORA);
			if (rem > 0) {
				words_add(" today and has ", C_TEXT, DET_NONE);
				snprintf(a, sizeof a, "%d reminder%s", rem, rem == 1 ? "" : "s");
				words_add(a, C_ACCENT, DET_PANDORA);
				words_add(" waiting.", C_TEXT, DET_NONE);
			} else {
				words_add(" today.", C_TEXT, DET_NONE);
			}
		}
	}
}

static void words_fill(void)
{
	if (!s_words.box) {
		return;
	}
	lv_obj_clean(s_words.box);
	s_words.n = 0;
	s_words.last = NULL;
	lv_obj_t *g = s_words.group = lv_spangroup_create(s_words.box);
	lv_obj_set_size(g, s_words.w, LV_SIZE_CONTENT);
	lv_spangroup_set_mode(g, LV_SPAN_MODE_BREAK);
	lv_obj_set_style_text_color(g, C_TEXT, 0);
	lv_obj_set_style_text_line_space(g, 14, 0);
	lv_obj_add_flag(g, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(g, words_clicked, LV_EVENT_CLICKED, NULL);
	words_write();
	/* as big as fits */
	const lv_font_t *normal[] = {font_44, font_34, font_26}, *big[] = {font_80, font_60, font_44};
	const lv_font_t **fonts = s_set.big ? big : normal;
	if (s_set.big) {
		lv_obj_set_style_text_line_space(g, 18, 0);
	}
	for (size_t i = 0; i < 3; i++) {
		lv_obj_set_style_text_font(g, fonts[i], 0);
		lv_spangroup_refresh(g);
		lv_obj_update_layout(g);
		if (lv_obj_get_height(g) <= s_words.h) {
			break;
		}
	}
	lv_obj_align(g, LV_ALIGN_LEFT_MID, 0, 0);
	struct tm tm;
	s_words.minute = time_ok(&tm) ? tm.tm_min : -1;
}

/* From tick(): the time is in the text */
static void words_tick(void)
{
	struct tm tm;
	if (s_words.box && time_ok(&tm) && tm.tm_min != s_words.minute) {
		words_fill();
	}
}

static void build_words(lv_obj_t *c, int cw, int ch)
{
	memset(&s_words, 0, sizeof s_words);
	int inset = ui.landscape ? 56 : 40, y0 = 18;
	s_words.w = cw + 2 * MARGIN - 2 * inset;
	const int cat = 138; /* Pandora under the text */
	s_words.h = ch - y0 - (GAP + (ui.landscape ? 46 : 3 * 46 + 2 * 12) + 18) - cat - GAP; /* links wrap in portrait */
	s_words.box = box(c, inset, y0, s_words.w, s_words.h, C_BG, 0);
	lv_obj_t *k = tile(c, inset - 12, y0 + s_words.h + GAP, s_words.w + 24, cat, DET_PANDORA);
	lv_obj_set_style_bg_color(k, C_BG, 0);
	lv_obj_set_style_border_width(k, 0, 0);
	cat_spot(k, 12, 5, s_words.w, cat - 10, 4, true, s_set.big ? font_34 : font_26, font_15);
	build_pills(c, MARGIN, y0 + s_words.h + GAP + cat + GAP, cw);
	words_fill();
}

/* ======================= Pandora view ======================= */
/* Her face large, the clock, the weather and the last thing she said. A tap on her is a stroke, on the words opens
 * her messages. */

static void cat_stroked(lv_event_t *e)
{
	static int strokes;
	bool enough = ++strokes % 5 == 0; /* she is a cat */
	face_moment(enough ? ART_GRUMPY : ART_LOVE, enough ? 2500 : 3500);
}

static void build_pandora(lv_obj_t *c, int cw, int ch)
{
	int y0 = 18, pills = ui.landscape ? 2 * 46 + 12 : 3 * 46 + 2 * 12, avail = ch - y0 - GAP - pills - 18;
	int dot = ui.landscape ? LV_MIN(avail, 480) / FACE_DOTS : 13, fs = dot * FACE_DOTS; /* the face */
	lv_obj_t *f = face_create(c, dot);
	lv_obj_add_event_cb(f, cat_stroked, LV_EVENT_CLICKED, NULL);
	int x, y, w;
	if (ui.landscape) { /* face | clock, weather, words */
		lv_obj_set_pos(f, MARGIN + 10, y0 + (avail - fs) / 2);
		x = MARGIN + 10 + fs + 50, y = y0, w = cw + MARGIN - x;
	} else { /* one under the other */
		lv_obj_set_pos(f, MARGIN + (cw - fs) / 2, y0);
		x = MARGIN, y = y0 + fs + GAP, w = cw;
	}
	ui.clock = text(c, font_clock, C_TEXT, x, y - 14, "--:--");
	ui.date = text(c, font_22, C_MUTED, x + 4, y + 140, "waiting for the time…");
	ui.outside = text_clip(c, font_22, C_MUTED, x + 4, y + 172, w - 4, "");
	int top = y + 218, h = y0 + avail - top;
	lv_obj_t *t = ui.cat_box = tile(c, x, top, w, h, DET_PANDORA);
	lv_obj_set_style_radius(t, 24, 0);
	ui.says = text(t, font_34, C_TEXT, 26, 22, "");
	lv_obj_set_width(ui.says, w - 52);
	lv_obj_set_style_max_height(ui.says, h - 70, 0);
	lv_label_set_long_mode(ui.says, LV_LABEL_LONG_MODE_DOTS);
	ui.says_when = text(t, font_15, C_MUTED, 0, 0, "");
	lv_obj_align(ui.says_when, LV_ALIGN_BOTTOM_LEFT, 26, -16);
	ui.says_grow = true;
	build_pills(c, MARGIN, y0 + avail + GAP, cw);
}

static void refresh_pandora(void)
{
	static char temp[64], sub[160];
	const cJSON *s = doc(SRC_STATUS);
	if (s) {
		weather_text(s, temp, sizeof temp, sub, sizeof sub, NULL, 0);
		lv_label_set_text_fmt(ui.outside, "%s · %s", temp, sub);
	}
}

static void build_bento(lv_obj_t *c, int cw);

static void build(void)
{
	lv_obj_t *scr = lv_screen_active();
	lv_obj_clean(scr);
	s_overlay = NULL;
	memset(&s_talk, 0, sizeof s_talk);
	memset(&ui, 0, sizeof ui);
	memset(&s_big, 0, sizeof s_big); /* big_tick() must not touch a deleted layout */
	int W = lv_display_get_horizontal_resolution(s_disp), H = lv_display_get_vertical_resolution(s_disp);
	ui.landscape = W > H;
	lv_obj_set_style_bg_color(scr, C_BG, 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

	s_content = lv_obj_create(scr);
	lv_obj_remove_style_all(s_content);
	lv_obj_set_pos(s_content, 0, HEADER_H);
	lv_obj_set_size(s_content, W, H - HEADER_H);
	lv_obj_set_scroll_dir(s_content, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(s_content, LV_SCROLLBAR_MODE_ACTIVE);
	/* clickable, so dragging on the gaps between tiles scrolls too */
	lv_obj_set_style_pad_bottom(s_content, 24, 0); /* room below the last tile when scrolled down */
	if (s_view == VIEW_TERM) {
		fonts_mono_init(); /* the header and pills use it too */
	}
	if (s_set.big) {
		fonts_big_init(s_view == VIEW_TERM);
	}
	build_header(W);

	lv_obj_t *c = s_content;
	int cw = W - 2 * MARGIN, ch = H - HEADER_H;
	switch (s_view) {
	case VIEW_TERM: build_term(c, cw, ch); break;
	case VIEW_WORDS: build_words(c, cw, ch); break;
	case VIEW_PANDORA: build_pandora(c, cw, ch); break;
	default:
		if (s_set.big) build_bento_big(c, cw, ch);
		else build_bento(c, cw);
		break;
	}
	practice_rebuild(); /* covers the dashboard while it is open */
}

static void build_bento(lv_obj_t *c, int cw)
{
	/* Bento: a tall row (clock, Pandora, budget, piano), a short row (Pi, home, Lotto), then the pills. Landscape fits
	 * without scrolling; portrait stacks the same tiles two to a row. */
	int x0 = MARGIN, y0 = 18, tall = 320, low = 210, y;
	if (ui.landscape) {
		int wide = (cw - 2 * GAP) * 13 / 33, col = (cw - 2 * GAP - wide) / 2;
		int x1 = x0 + wide + GAP, x2 = x1 + col + GAP;
		int a = 340, b = 292, d = (cw - 3 * GAP - a - b) / 2; /* a: the widest time in font_clock_s */
		build_clock(c, x0, y0, a, tall);
		build_cat(c, x0 + a + GAP, y0, b, tall);
		build_budget(c, x0 + a + b + 2 * GAP, y0, d, tall);
		build_piano(c, x0 + a + b + d + 3 * GAP, y0, d, tall);
		y = y0 + tall + GAP;
		build_pi(c, x0, y, wide, low);
		build_home(c, x1, y, col, low);
		build_lotto(c, x2, y, col, low);
	} else {
		int col = (cw - GAP) / 2, x1 = x0 + col + GAP;
		build_clock(c, x0, y0, col, tall);
		build_cat(c, x1, y0, col, tall);
		y = y0 + tall + GAP;
		build_budget(c, x0, y, col, tall);
		build_piano(c, x1, y, col, tall);
		y += tall + GAP;
		build_pi(c, x0, y, cw, low);
		y += low + GAP;
		build_home(c, x0, y, col, low);
		build_lotto(c, x1, y, col, low);
	}
	build_pills(c, x0, y + low + GAP, cw);
}

/* ======================= refresh ======================= */

/* Header and pills: the same in every view */
static void refresh_shared(void)
{
	char buf[200];
	const cJSON *s = doc(SRC_STATUS);
	if (s) {
		/* "13/13 running"; portrait keeps just "13/13" */
		snprintf(buf, sizeof buf, "%s", jstr(s, "containers"));
		if (s_compact_header) {
			char *sp = strchr(buf, ' ');
			if (sp) {
				*sp = 0;
			}
		}
		set(ui.containers, buf);
		bool stopped = cJSON_GetArraySize(cJSON_GetObjectItem(s, "stopped")) > 0;
		set_dot(ui.containers_dot, stopped ? C_BAD : C_OK);
		if (s_compact_header && s_view != VIEW_TERM) { /* no room for both: this one only when something stopped */
			lv_obj_set_flag(lv_obj_get_parent(ui.containers), LV_OBJ_FLAG_HIDDEN, !stopped);
			lv_obj_set_flag(lv_obj_get_parent(ui.wifi), LV_OBJ_FLAG_HIDDEN, stopped);
		}
		snprintf(buf, sizeof buf, "updated %s", jstr(s, "updated"));
		set(ui.updated, buf);
		snprintf(buf, sizeof buf, "Claude · session %s · week %s", jstr(s, "claude_5h_left"),
		         jstr(s, "claude_week_left"));
		set(ui.claude, buf);
	}

	const cJSON *yr = doc(SRC_YEAR);
	if (ui.year) {
		bool open = cJSON_IsTrue(cJSON_GetObjectItem(yr, "available"));
		if (open) {
			set(ui.year, jstr(yr, s_view == VIEW_TERM ? "year" : "title")); /* Term's bar stays one line */
		}
		lv_obj_set_flag(lv_obj_get_parent(ui.year), LV_OBJ_FLAG_HIDDEN, !open);
	}

	/* Alerts: notifications.json {"items":[{"when","level","text"}...]}, newest first, last 24 h */
	const cJSON *al = doc(SRC_ALERTS);
	int n_alerts = al ? cJSON_GetArraySize(cJSON_GetObjectItem(al, "items")) : 0;
	if (n_alerts > 0 && ui.alerts) {
		int worst = 0; /* 0 info, 1 warn, 2 bad */
		const cJSON *it;
		cJSON_ArrayForEach(it, cJSON_GetObjectItem(al, "items"))
		{
			const char *lv = jstr(it, "level");
			worst = strcmp(lv, "bad") == 0 ? 2 : (strcmp(lv, "warn") == 0 && worst < 1 ? 1 : worst);
		}
		const cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItem(al, "items"), 0);
		snprintf(buf, sizeof buf, "%d alert%s · %s", n_alerts, n_alerts == 1 ? "" : "s", jstr(first, "text"));
		/* the whole text is in its details: keep the pill short (cut on a whole UTF-8 character) */
		size_t cut = 34;
		if (strlen(buf) > cut) {
			while (cut > 0 && ((unsigned char)buf[cut] & 0xC0) == 0x80) {
				cut--;
			}
			strcpy(buf + cut, "…");
		}
		set(ui.alerts, buf);
		set_dot(ui.alerts_dot, worst == 2 ? C_BAD : worst == 1 ? C_WARN : C_ACCENT);
		lv_obj_remove_flag(lv_obj_get_parent(ui.alerts), LV_OBJ_FLAG_HIDDEN);
	} else if (ui.alerts) {
		lv_obj_add_flag(lv_obj_get_parent(ui.alerts), LV_OBJ_FLAG_HIDDEN);
	}

	/* Meals pill: the next meal; the menu is in its details */
	const cJSON *day = NULL, *next = next_meal(&day);
	if (!ui.meals) {
		/* hidden in Settings */
	} else if (!doc(SRC_DIET)) {
		set(ui.meals, "Meals · no menu");
		set_dot(ui.meals_dot, C_MUTED);
	} else if (!next) {
		set(ui.meals, "Meals · all eaten");
		set_dot(ui.meals_dot, C_OK);
	} else {
		const char *st = jstr(next, "status");
		bool today = cJSON_IsTrue(cJSON_GetObjectItem(day, "today"));
		snprintf(buf, sizeof buf, "Meals · %s%s%s %s%s", today ? "" : jstr(day, "date"), today ? "" : " ",
		         jstr(next, "time"), jstr(next, "meal"), strcmp(st, "due") == 0 ? " · now" : "");
		set(ui.meals, buf);
		set_dot(ui.meals_dot, meal_color(st));
	}
}

static void refresh_bento(void)
{
	char buf[200], sub[160];
	const cJSON *s = doc(SRC_STATUS);
	if (s) {
		lv_label_set_text(ui.weather_icon, weather_symbol(jstr(s, "weather_sky")));
		face_small_set(ui.weather_cat, weather_art());
		weather_text(s, buf, sizeof buf, sub, sizeof sub, NULL, 0);
		set(ui.weather_temp, buf);
		set(ui.weather_sub, sub);

		uptime_text(s, buf, sizeof buf);
		set(ui.uptime, buf);
		double t = jnum(s, "temp", 0);
		lv_label_set_text_fmt(ui.temp, "%.0f °C", t);
		lv_bar_set_value(ui.temp_bar, (int)(t * 100 / 85), LV_ANIM_OFF);
		lv_obj_set_style_bg_color(ui.temp_bar, t < 60 ? C_OK : t < 70 ? C_WARN : C_BAD, LV_PART_INDICATOR);
		set(ui.disk, jstr(s, "disk_free"));
		set(ui.power, jstr(s, "power"));
		lv_obj_set_style_text_color(ui.power, strcmp(jstr(s, "power"), "OK") == 0 ? C_OK : C_BAD, 0);
		pandora_text(s, buf, sizeof buf);
		set(ui.pandora, buf);
	}

	const cJSON *q = doc(SRC_QUICK);
	if (q) {
		lv_bar_set_value(ui.cpu_bar, (int)jnum(q, "cpu", 0), LV_ANIM_OFF);
		lv_label_set_text_fmt(ui.cpu, "%.0f %%", jnum(q, "cpu", 0));
		lv_bar_set_value(ui.mem_bar, (int)jnum(q, "mem", 0), LV_ANIM_OFF);
		lv_label_set_text_fmt(ui.mem, "%.0f %%", jnum(q, "mem", 0));
	}

	if (hours_text(buf, sizeof buf)) {
		set(ui.hours, buf);
	}

	const cJSON *f = doc(SRC_FINANCE);
	if (f) {
		struct tm tm;
		if (time_ok(&tm)) {
			snprintf(buf, sizeof buf, "BUDGET · %s", MONTHS[tm.tm_mon]);
			for (char *p = buf; *p; p++) *p = toupper((unsigned char)*p);
			set(ui.budget_title, buf);
		}
		set(ui.fin_updated, jstr(f, "updated"));
		set(ui.month_out, jstr(f, "month_out"));
		/* this month's spending against all of last month */
		int pct = spend_pct(f);
		if (pct >= 0) {
			lv_bar_set_value(ui.spend_bar, pct > 100 ? 100 : pct, LV_ANIM_OFF);
			lv_obj_set_style_bg_color(ui.spend_bar, pct > 100 ? C_WARN : C_ACCENT, LV_PART_INDICATOR);
			lv_label_set_text_fmt(ui.spend_pct, "%d%% of last month", pct);
		}
		set(ui.top_month, jstr(f, "top_month"));
		set(ui.last_month, jstr(f, "last_month_out"));
		if (s_show_balance) {
			set(ui.balance, jstr(f, "balance"));
		}
	}

	const cJSON *l = doc(SRC_LOTTO);
	if (l) {
		/* the prize big, then when and the Plus prize */
		char when[48], prize[64], plus[48];
		lotto_text(l, when, sizeof when, prize, sizeof prize, plus, sizeof plus);
		set(ui.lotto_prize, prize);
		snprintf(buf, sizeof buf, "%s%s%s", when, *when && *plus ? " · " : "", plus);
		set(ui.lotto_when, buf);
		snprintf(buf, sizeof buf, "Eurojackpot %s", jstr(l, "next_euro"));
		set(ui.lotto_euro, buf);
		snprintf(buf, sizeof buf, "Last draw %s", jstr(l, "last_draw"));
		set(ui.lotto_last, buf);
	}
	const cJSON *r = doc(SRC_RECEIPTS);
	if (r) {
		snprintf(buf, sizeof buf, "Receipts · waiting: %s", jstr(r, "waiting"));
		set(ui.receipts, buf);
	}
	const cJSON *dv = doc(SRC_DEVICES);
	if (dv) {
		snprintf(buf, sizeof buf, "%s devices online", jstr(dv, "count"));
		set(ui.devices, buf);
	}

	int n;
	cJSON **songs = ui_songs(&n);
	if (doc(SRC_SONGS)) {
		lv_label_set_text_fmt(ui.song_count, "%d songs", n);
	}
	for (int i = 0; i < TILE_SONGS; i++) {
		lv_label_set_text(ui.song_title[i], i < n ? jstr(songs[i], "title") : "");
		if (i < n) {
			song_meta(songs[i], buf, sizeof buf, false);
		}
		lv_label_set_text(ui.song_meta[i], i < n ? buf : "");
	}
	free(songs);
}

static void refresh_tiles(void)
{
	refresh_shared();
	switch (s_view) {
	case VIEW_TERM: lv_async_call(term_fill_async, NULL); break; /* callers include ui_init on the small main stack */
	case VIEW_WORDS: words_fill(); break;
	case VIEW_PANDORA: refresh_pandora(); break;
	default:
		if (s_set.big) refresh_bento_big();
		else refresh_bento();
		break;
	}
}

/* ======================= clock, rotation, remote ======================= */

/* Build the screen again (new rotation or view) and reopen the details that were open */
static void rebuild(void)
{
	detail_t open = s_detail;
	build();
	refresh_tiles();
	if (open != DET_NONE) {
		bool opened_itself = s_talk_auto;
		open_detail(open);
		s_talk_auto = opened_itself;
	}
}

static void apply_rotation(int deg)
{
	static const lv_display_rotation_t rot[] = {LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90,
	                                            LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270};
	if (s_rot != deg) { /* not at the start */
		face_moment(ART_GRUMPY, 3000);
	}
	s_rot = deg;
	lv_display_set_rotation(s_disp, rot[deg / 90]);
	rebuild();
	ESP_LOGI(TAG, "screen rotated to %d°", deg);
}

static void set_view(view_t v)
{
	if (v == s_view || v >= VIEW_COUNT) {
		return;
	}
	s_view = v;
	s_set.view = v;
	settings_save();
	rebuild();
	ESP_LOGI(TAG, "view: %s", VIEW_NAME[v]);
}

static void view_async(void *v)
{
	set_view((view_t)(intptr_t)v);
}

/* The pressed pill is deleted by the rebuild: switch after this event */
static void view_clicked(lv_event_t *e)
{
	lv_async_call(view_async, lv_event_get_user_data(e));
}

/* On battery the backlight goes off after the minutes set in Settings without a touch. The display itself keeps running, so
 * a tap brings the picture back at once. Not on power, nor while the camera is watched (its red warning must be
 * seen), someone talks or the practice screen is open; those also bring the light back. LVGL task only. */
static volatile bool s_dark;
static uint32_t s_needed_at; /* last time there was a reason to stay on other than a touch (lv_tick) */

static void screen_dark(bool dark, const char *why)
{
	if (dark == s_dark) {
		return;
	}
	int lit = s_lit > 0 ? s_lit : s_set.day;
	if (!dark) {
		power_screen_dark(false); /* full speed before the light: see power.c */
	}
	s_dark = dark;
	s_brightness = dark ? 0 : lit;
	bsp_display_brightness_set(s_brightness);
	battery_set_brightness(s_brightness);
	if (dark) {
		power_screen_dark(true);
	}
	ESP_LOGI(TAG, "screen %s: %s, processor %d MHz", dark ? "off" : "on", why, power_cpu_mhz());
}

/* Lying on its screen: quiet, and dark even on power (not while the camera is watched, whose warning stays on, nor
 * during practice). Picking it up brings both back; the Do not disturb setting itself is left alone. */
static void face_down_update(void)
{
	static bool was;
	bool down = orient_face_down();
	if (down != was) {
		was = down;
		talk_set_quiet(down);
		if (!down) {
			s_needed_at = lv_tick_get();
			screen_dark(false, "picked up");
		}
	}
}

static void screen_off_update(void)
{
	face_down_update();
	if (orient_face_down() && !(camera_live() && !camera_blocked()) && !practice_active()) {
		screen_dark(true, "face down");
		return;
	}
	talk_info_t tk = talk_info();
	const char *why = battery_info().state != BATT_DISCHARGING ? "on power"
	                  : camera_live() && !camera_blocked()      ? "camera"
	                  : tk.mic || tk.incoming                   ? "talk"
	                  : practice_active()                       ? "practice"
	                  : reminder_ringing()                      ? "reminder"
	                                                            : NULL;
	if (why) {
		s_needed_at = lv_tick_get();
		screen_dark(false, why);
	} else if (!s_dark && s_set.off_min && lv_tick_elaps(s_needed_at) > s_set.off_min * 60000u &&
	           lv_display_get_inactive_time(s_disp) > s_set.off_min * 60000u) {
		screen_dark(true, "not used");
	}
}

bool ui_screen_dark(void)
{
	return s_dark;
}

static bool s_reminder_shown;

/* The list from the SD card may be older than an answer in Telegram: only when homepi stays away */
static void reminders_tick(void)
{
	bool usable = !s_docs->saved[SRC_REMINDERS] || pi_state() == PI_OFFLINE;
	reminder_update(usable ? doc(SRC_REMINDERS) : NULL);
	s_reminder_shown = reminder_card() != NULL;
}

bool ui_reminder_shown(void)
{
	return s_reminder_shown;
}

/* What she is up to, from what is going on at home, the weather and the time of day. Every 10 minutes she may change her
 * mind. */
/* What homepi's words for the sky look like (weather.py) */
static art_t weather_art(void)
{
	static const struct {
		const char *word;
		art_t art;
	} SKY[] = {{"nieg", ART_SNOW}, {"nie\u017c", ART_SNOW}, {"deszcz", ART_RAIN}, {"ulew", ART_RAIN}, {"awk", ART_RAIN},
	           {"burz", ART_RAIN}, {"pochmur", ART_CLOUD}, {"zachmurz", ART_CLOUD}, {"mg", ART_CLOUD}, {"zmien", ART_CLOUD}, {"brak", ART_CLOUD}};
	const char *sky = jstr(doc(SRC_STATUS), "weather_sky");
	for (int i = 0; i < sizeof SKY / sizeof SKY[0]; i++) {
		if (strstr(sky, SKY[i].word)) {
			return SKY[i].art;
		}
	}
	struct tm tm;
	return *sky && !(time_ok(&tm) && (tm.tm_hour < 7 || tm.tm_hour >= 20)) ? ART_SUN : ART_NIGHT;
}

static art_t cat_mood(const char **why)
{
	static bool played;
	static uint32_t played_at;
	if (practice_active()) {
		played = true;
		played_at = lv_tick_get();
	} else if (played && lv_tick_elaps(played_at) > 30 * 60000) {
		played = false;
	}
	const cJSON *s = doc(SRC_STATUS), *al = cJSON_GetObjectItem(doc(SRC_ALERTS), "items"), *it;
	time_t now = time(NULL);
	if (pi_state() == PI_OFFLINE) {
		return *why = "homepi does not answer!", ART_ALARM;
	}
	if (cJSON_GetArraySize(cJSON_GetObjectItem(s, "stopped")) > 0) {
		return *why = "Something stopped on homepi!", ART_ALARM;
	}
	cJSON_ArrayForEach(it, al)
	{
		if (strcmp(jstr(it, "level"), "bad") == 0 && now - (time_t)jnum(it, "time", 0) < 3600) {
			return *why = "There is an alert!", ART_ALARM;
		}
	}
	if (played) {
		return *why = "Humming what you played", ART_PIANO;
	}
	struct tm tm;
	if (!time_ok(&tm)) {
		return *why = "Awake", ART_SIT;
	}
	if (is_night(tm.tm_hour)) {
		return *why = "Asleep", ART_SLEEP;
	}
	typedef struct {
		art_t art;
		const char *why;
	} idea_t;
	static const idea_t MORNING[] = {{ART_HUNGRY, "The bowl is empty"}, {ART_STRETCH, "Stretching"}, {ART_GRUMPY, "It is too early"},
	                                 {ART_WAVE, "Good morning"}},
	                    DAY[] = {{ART_LOAF, "Being a loaf"}, {ART_SLEEP, "Napping"}, {ART_BOX, "Found a box"}, {ART_SIT, "Watching you"},
	                             {ART_COMPUTER, "Helping homepi"}, {ART_BOOK, "Reading"}, {ART_DETECTIVE, "Looking for clues"}, {ART_STRETCH, "Stretching"}},
	                    EVENING[] = {{ART_SIT, "Watching you"}, {ART_BOX, "In the mood to play"}, {ART_LOAF, "Being a loaf"},
	                                 {ART_HUNGRY, "Time for supper"}, {ART_WAVE, "Glad you are home"}},
	                    LATE[] = {{ART_NIGHT, "Looking at the moon"}, {ART_LOAF, "Getting sleepy"}};
	uint32_t dice = (uint32_t)(now / 600) * 2654435761u >> 16;
	bool feast = (tm.tm_mon == 11 && ((tm.tm_mday >= 24 && tm.tm_mday <= 26) || tm.tm_mday == 31)) ||
	             (tm.tm_mon == 0 && tm.tm_mday == 1); /* Christmas, New Year */
	if (feast && dice % 3 == 0) {
		return *why = "Celebrating", ART_PARTY;
	}
	const cJSON *fc = doc(SRC_FORECAST), *h = cJSON_GetObjectItem(fc, "hourly");
	int i0 = forecast_now_index(fc);
	if (i0 >= 0 && dice % 2 == 0 && fmax(arr_num(h, "precipitation", i0), arr_num(h, "precipitation", i0 + 1)) >= 0.2) {
		return *why = "It is raining", ART_RAIN;
	}
	if (tm.tm_wday >= 1 && tm.tm_wday <= 5 && tm.tm_hour >= 9 && tm.tm_hour < 17 && !feast && dice % 5 < 2) {
		return *why = "Working from home", ART_CODE;
	}
	int until = (s_set.from - tm.tm_hour + 24) % 24; /* hours until the night */
#define IDEA(list) (*why = list[dice / 6 % (sizeof list / sizeof *list)].why, list[dice / 6 % (sizeof list / sizeof *list)].art)
	return tm.tm_hour < 10 ? IDEA(MORNING) : tm.tm_hour < 17 ? IDEA(DAY) : until <= 2 ? IDEA(LATE) : IDEA(EVENING);
#undef IDEA
}

/* A picture that goes with what she has just said, while it stands out */
static const cJSON *cat_messages(void)
{
	return doc(SRC_PANDORA);
}

/* The view's words, time and mood */
static void says_fill(const char *mood)
{
	static char words[330], line[160];
	char when[48];
	if (!ui.says) {
		return;
	}
	if (!pandora_latest(words, sizeof words, when, sizeof when)) {
		strcpy(words, "Mrrr.");
		when[0] = '\0';
	}
	if (strcmp((const char *)lv_obj_get_user_data(ui.says) ?: "", words) != 0) { /* the label's own text ends in dots when cut */
		static char shown[sizeof words];
		strcpy(shown, words);
		lv_obj_set_user_data(ui.says, shown);
		if (ui.says_grow) {
			lv_obj_set_style_text_font(ui.says, strlen(words) <= 130 ? font_34 : strlen(words) <= 230 ? font_26 : font_22, 0);
		}
		lv_label_set_text(ui.says, words);
	}
	int n = pandora_unread();
	line[0] = '\0';
	if (*when) snprintf(line, sizeof line, "%s · ", when);
	if (n > 0) snprintf(line + strlen(line), sizeof line - strlen(line), "%d new · ", n);
	strlcat(line, mood, sizeof line);
	set_if_changed(ui.says_when, line);
}

static void cat_tick(void)
{
	const char *why;
	struct tm tm;
	art_t art = cat_mood(&why);
	bool is_alarmed = art == ART_ALARM;
	face_set(art);
	face_freeze(s_dark);
	bool night = time_ok(&tm) && is_night(tm.tm_hour);
	bool covered = s_dark || night || practice_active() || reminder_card() || (camera_live() && !camera_blocked()) ||
	               (s_detail != DET_NONE && s_detail != DET_PANDORA);
	bool spoke;
	if (pandora_update(!covered && !s_set.hush, &spoke)) {
		/* her open panel gets the new message too, unless someone is reading further down */
		if (s_detail == DET_PANDORA && s_body && lv_obj_get_scroll_y(s_body) < 20 && pandora_panel_plain()) {
			open_detail(DET_PANDORA);
		}
	}
	says_fill(why);

	/* what she has just said stands out for a while */
	static uint32_t lit_at;
	static bool lit;
	if (spoke) {
		lit = true;
		if (!is_alarmed) face_moment(pandora_latest_art(), 25000);
		lit_at = lv_tick_get();
	} else if (lit && lv_tick_elaps(lit_at) > 25000) {
		lit = false;
	}
	if (ui.cat_box) {
		lv_obj_set_style_border_color(ui.cat_box, lit ? C_ACCENT : C_LINE, 0);
	} else if (ui.says) {
		lv_obj_set_style_text_color(ui.says, lit ? C_ACCENT : C_TEXT, 0);
	}
}

static void tick(lv_timer_t *t)
{
	reminders_tick(); /* before the light: a new one switches it on */
	screen_off_update();
	cat_tick();
	if (s_detail == DET_GUEST && lv_display_get_inactive_time(s_disp) > GUEST_CLOSE_MS) {
		close_detail(NULL);
	}
	int want = s_forced >= 0 ? s_forced : orient_rotation();
	if (want >= 0 && want != s_rot) {
		apply_rotation(want);
	}
	if (s_scroll_by) {
		int dy = s_scroll_by;
		s_scroll_by = 0;
		lv_obj_scroll_by_bounded(s_body && s_overlay ? s_body : s_content, 0, -dy, LV_ANIM_ON);
	}
	if (s_scroll_req >= 0) {
		lv_obj_scroll_to_y(s_content, s_scroll_req, LV_ANIM_ON);
		s_scroll_req = -1;
	}

	if (s_view_req >= 0) {
		view_t v = (view_t)s_view_req;
		s_view_req = -1;
		set_view(v);
	}
	if (s_size_req >= 0) {
		int big = s_size_req;
		s_size_req = -1;
		if (big != s_set.big) {
			s_set.big = big;
			settings_save();
			rebuild();
		}
	}
	if (s_view == VIEW_TERM) {
		term_tick();
	} else if (s_view == VIEW_WORDS) {
		words_tick();
	} else {
		big_tick();
	}

	struct tm tm;
	if (time_ok(&tm)) {
		if (ui.clock) {
			lv_label_set_text_fmt(ui.clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
			lv_label_set_text_fmt(ui.date, "%s, %d %s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
		}
		int want_b = is_night(tm.tm_hour) ? s_set.night : s_set.day;
		s_lit = want_b;
		if (want_b != s_brightness && !s_dark) {
			bsp_display_brightness_set(want_b);
			s_brightness = want_b;
			battery_set_brightness(want_b);
		}
	}

	bool cam_locked = camera_blocked();
	set_dot(ui.cam_dot, cam_locked ? C_OK : C_WARN);
	const char *cam_text = cam_locked ? "Camera locked" : "Camera unlocked";
	if (strcmp(lv_label_get_text(ui.cam), cam_text) != 0) {
		lv_label_set_text(ui.cam, cam_text);
	}
	cam_warning_update();

	talk_info_t tk = talk_info();
	set_dot(ui.talk_dot, tk.off ? C_WARN : tk.listeners > 0 ? C_OK : C_MUTED);
	set_if_changed(ui.talk, tk.off ? "Talk · do not disturb" : tk.listeners > 0 ? "Talk · someone is listening" : "Talk");

	batt_info_t bi = battery_info();
	char bt[64];
	battery_text(&bi, bt, sizeof bt);
	if (s_compact_header) {
		char *dot = strstr(bt, " · "); /* portrait: "76%" instead of "76% · 3 h 10 min" */
		if (dot) {
			*dot = 0;
		}
	}
	lv_label_set_text(ui.batt, bt);
	set_dot(ui.batt_dot, bi.state == BATT_CHARGING || bi.state == BATT_FULL ? C_OK
	                     : bi.state == BATT_DISCHARGING ? (bi.percent < 20 ? C_BAD : bi.percent < 40 ? C_WARN : C_OK)
	                                                    : C_MUTED);

	switch (tab5_wifi_state()) {
	case WIFI_STATE_CONNECTED: set_dot(ui.wifi_dot, C_OK); lv_label_set_text(ui.wifi, "Wi-Fi"); break;
	case WIFI_STATE_CONNECTING: set_dot(ui.wifi_dot, C_WARN); lv_label_set_text(ui.wifi, "Wi-Fi…"); break;
	case WIFI_STATE_NOT_SET_UP: set_dot(ui.wifi_dot, C_BAD); lv_label_set_text(ui.wifi, "Wi-Fi not set up"); break;
	case WIFI_STATE_FAILED: set_dot(ui.wifi_dot, C_BAD); lv_label_set_text(ui.wifi, "Wi-Fi chip error"); break;
	default: set_dot(ui.wifi_dot, C_MUTED); lv_label_set_text(ui.wifi, "Wi-Fi off");
	}

	switch (pi_state()) {
	case PI_OK: set_dot(ui.pi_dot, C_OK); set_if_changed(ui.pi, "homepi"); break;
	case PI_WAITING:
		set_dot(ui.pi_dot, C_WARN);
		set_if_changed(ui.pi, "homepi…");
		if (s_docs->saved[SRC_STATUS]) set_dot(ui.containers_dot, C_MUTED);
		break;
	case PI_OFFLINE: {
		char age[16], off[40];
		data_age(SRC_STATUS, age, sizeof age);
		snprintf(off, sizeof off, *age ? "offline · %s" : "homepi offline", age);
		set_dot(ui.pi_dot, C_BAD);
		set_dot(ui.containers_dot, C_MUTED); /* nobody knows what runs now */
		set_if_changed(ui.pi, off);
		break;
	}
	}
}

/* Touch reports panel (portrait) coordinates; LVGL turns them with the display rotation itself.
 * This wrapper logs presses, which helps when checking taps remotely, and lets a tap on the dark screen only
 * switch the light on. */
static lv_indev_read_cb_t s_touch_read;

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	static lv_indev_state_t last;
	s_touch_read(indev, data);
	if (orient_face_down()) {
		data->state = LV_INDEV_STATE_RELEASED; /* the table is not a finger */
	}
	if (data->state == LV_INDEV_STATE_PRESSED && last != LV_INDEV_STATE_PRESSED) {
		ESP_LOGI(TAG, "touch at panel %d,%d", (int)data->point.x, (int)data->point.y);
		if (s_dark) {
			screen_dark(false, "touch");
			/* This press must not hit anything. The panel is read on its interrupt, and LVGL polls it only during
			 * a press it handles: poll here too, or the finger going up could be missed (LVGL stops it then). */
			lv_indev_wait_release(indev);
			lv_timer_resume(lv_indev_get_read_timer(indev));
		}
	}
	last = data->state;
}

/* What the screen shows, for screenshots: the red camera warning while it covers the screen */
lv_obj_t *ui_shown_object(void)
{
	if (s_cam_warn && !lv_obj_has_flag(s_cam_warn, LV_OBJ_FLAG_HIDDEN)) {
		return s_cam_warn;
	}
	if (reminder_card()) {
		return reminder_card();
	}
	return lv_screen_active();
}

lv_draw_buf_t *ui_snapshot(void)
{
	if (s_qr_cover) {
		lv_obj_remove_flag(s_qr_cover, LV_OBJ_FLAG_HIDDEN);
	}
	lv_draw_buf_t *snap = lv_snapshot_take(ui_shown_object(), LV_COLOR_FORMAT_RGB888);
	if (s_qr_cover) {
		lv_obj_add_flag(s_qr_cover, LV_OBJ_FLAG_HIDDEN);
	}
	return snap;
}

void ui_scroll_by(int dy)
{
	s_scroll_by += dy;
}

void ui_scroll_to(int y)
{
	s_scroll_req = y < 0 ? 0 : y;
}

bool ui_set_size(const char *name)
{
	if (strcasecmp(name, "big") == 0 || strcasecmp(name, "normal") == 0) {
		s_size_req = strcasecmp(name, "big") == 0;
		return true;
	}
	return false;
}

bool ui_set_view(const char *name)
{
	for (int v = 0; v < VIEW_COUNT; v++) {
		if (strcasecmp(name, VIEW_NAME[v]) == 0) {
			s_view_req = v;
			return true;
		}
	}
	return false;
}

const char *ui_view_name(void)
{
	return VIEW_NAME[s_view];
}

void ui_force_rotation(int deg)
{
	s_forced = deg;
}

int ui_rotation_deg(void)
{
	return s_rot;
}

bool ui_rotation_forced(void)
{
	return s_forced >= 0;
}

/* Redraw only whole blocks of 16 x 16 pixels (64 wide: what the PPA writes at once). The PPA, which rotates every
 * redrawn strip, works in such blocks, and with a partly filled last one it sometimes never finished while the
 * camera kept the memory busy (seen with 1024 x 70). LVGL waits for it forever, so the screen froze. LVGL also
 * asks here how many rows fit its buffer, so the strips come out whole too. */
static void whole_blocks(lv_event_t *e)
{
	lv_area_t *a = lv_event_get_param(e);
	lv_display_t *d = lv_event_get_target(e);
	a->x1 &= ~63;
	a->y1 &= ~15;
	a->x2 = LV_MIN(a->x2 | 63, lv_display_get_horizontal_resolution(d) - 1);
	a->y2 = LV_MIN(a->y2 | 15, lv_display_get_vertical_resolution(d) - 1);
}

void ui_init(lv_display_t *disp, homepi_docs_t *docs)
{
	s_disp = disp;
	s_docs = docs;
	lv_display_add_event_cb(disp, whole_blocks, LV_EVENT_INVALIDATE_AREA, NULL);

	lv_indev_t *touch = bsp_display_get_input_dev();
	s_touch_indev = touch;
	if (touch) {
		s_touch_read = lv_indev_get_read_cb(touch);
		lv_indev_set_read_cb(touch, touch_read);
	}

	stats_start();
	settings_load();
	battery_set_limit(s_set.charge);
	pandora_init(cat_messages);
	theme_apply(s_set.theme);
	s_view = (view_t)s_set.view;
	if (s_set.rot >= 0) { /* "Stay as now" in Settings */
		s_forced = s_rot = s_set.rot;
	}
	apply_rotation(s_rot);
	cam_warning_build();
	lv_timer_create(tick, 500, NULL);
	lv_timer_create(talk_tick, 100, NULL);
	tick(NULL);
}

void ui_refresh(void)
{
	const cJSON *q = doc(SRC_QUICK);
	if (q) {
		stats_pi(jnum(q, "cpu", 0)); /* the Pi's history for the graphs */
	}
	pi_net_update();
	internet_update();
	refresh_tiles();
}
