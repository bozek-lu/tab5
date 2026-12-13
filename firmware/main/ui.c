#include "ui.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#include "battery.h"
#include "power.h"
#include "talk.h"
#include "camera.h"
#include "fonts.h"
#include "orient.h"
#include "practice.h"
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
} detail_t;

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
	lv_obj_t *containers_dot, *containers, *updated, *wifi_dot, *wifi, *pi_dot, *pi, *batt_dot, *batt, *cam_dot, *cam, *pills;
	int pills_y;
	lv_obj_t *clock, *date;
	lv_obj_t *weather_icon, *weather_temp, *weather_sub, *rain, *rain_hours, *wind, *sun, *hours;
	lv_obj_t *uptime, *cpu_bar, *cpu, *mem_bar, *mem, *temp_bar, *temp, *disk, *power;
	lv_obj_t *meals_title, *meals_kcal, *meal_dot[3], *meal_line[3], *meal_state[3], *meal_name[3];
	lv_obj_t *budget_title, *fin_updated, *month_out, *top_month, *last_month, *balance;
	lv_obj_t *song_count, *song_title[TILE_SONGS], *song_meta[TILE_SONGS];
	lv_obj_t *claude, *pandora, *lotto, *receipts, *devices, *alerts, *alerts_dot, *talk, *talk_dot;
	lv_obj_t *diet_card;
	int diet_x, diet_y, diet_w;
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
static lv_obj_t *pill(lv_obj_t *parent, int height, lv_obj_t **dot_out, detail_t detail)
{
	lv_obj_t *p = row(parent, 8);
	lv_obj_set_height(p, height);
	lv_obj_set_style_pad_hor(p, 16, 0);
	lv_obj_set_style_radius(p, height / 2, 0);
	lv_obj_set_style_bg_color(p, C_PANEL2, 0);
	lv_obj_set_style_bg_color(p, C_LINE, LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(p, C_LINE, 0);
	lv_obj_set_style_border_width(p, 1, 0);
	if (detail != DET_NONE) {
		lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_add_event_cb(p, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)detail);
	}
	if (dot_out) {
		lv_obj_t *dot = box(p, 0, 0, 10, 10, C_MUTED, LV_RADIUS_CIRCLE);
		*dot_out = dot;
	}
	lv_obj_t *l = text(p, font_17, C_TEXT, 0, 0, "…");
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
	return s_docs ? s_docs->doc[s] : NULL;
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

/* Portrait header is too narrow for everything: no title or "updated", shorter pill texts */
static bool s_compact_header;

static void build_header(int W)
{
	s_compact_header = W < lv_display_get_vertical_resolution(s_disp);
	lv_obj_t *hdr = box(lv_screen_active(), 0, 0, W, HEADER_H, C_PANEL, 0);
	lv_obj_set_style_border_color(hdr, C_LINE, 0);
	lv_obj_set_style_border_width(hdr, 1, 0);
	lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_t *left = row(hdr, 14);
	lv_obj_align(left, LV_ALIGN_LEFT_MID, MARGIN, 0);
	if (!s_compact_header) {
		text(left, font_22, C_TEXT, 0, 0, "homepi");
	}
	ui.containers = pill(left, 40, &ui.containers_dot, DET_PI);
	ui.updated = text(left, font_15, C_MUTED, 0, 0, "");
	if (s_compact_header) {
		lv_obj_add_flag(ui.updated, LV_OBJ_FLAG_HIDDEN);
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

static void build_clock(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_DEVICE);
	ui.clock = text(t, font_clock, C_TEXT, 14, -4, "--:--");
	ui.date = text(t, font_22, C_MUTED, 22, h - 56, "waiting for the time…");
}

static void build_weather(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_WEATHER);
	ui.weather_icon = text(t, font_symbols, C_TEXT, 20, 16, "");
	ui.weather_temp = text(t, font_34, C_TEXT, 92, 16, "–");
	ui.weather_sub = text_clip(t, font_15, C_MUTED, 94, 60, w - 114, "");
	const char *caps[] = {"Rain", "Rain hours", "Wind", "Sun"};
	lv_obj_t **vals[] = {&ui.rain, &ui.rain_hours, &ui.wind, &ui.sun};
	bool wide = w >= 600;
	int cw = wide ? (w - 40) / 4 : (w - 40) / 2;
	for (int i = 0; i < 4; i++) {
		int cx = 20 + (wide ? i : i % 2) * cw;
		int cy = wide ? 104 : 104 + (i / 2) * 62;
		text(t, font_15, C_MUTED, cx, cy, caps[i]);
		*vals[i] = text_clip(t, font_20, C_TEXT, cx, cy + 22, cw - 10, "–");
	}
	int hy = wide ? 162 : 236;
	text(t, font_15, C_MUTED, 20, hy, "Next hours");
	ui.hours = text_clip(t, font_17, C_TEXT, 20, hy + 22, w - 40, "–");
	if (wide) {
		lv_obj_set_pos(ui.hours, 120, hy - 1);
		lv_obj_set_width(ui.hours, w - 140);
	}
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
		int ry = 58 + i * 34;
		text(t, font_17, C_TEXT, 20, ry, names[i]);
		*bars[i] = bar(t, 110, ry + 6, w - 110 - 90);
		*vals[i] = text_right(t, font_17, C_TEXT, 20, ry, "–");
	}
	int bw = (w - 50) / 2;
	ui.disk = stat_box(t, 20, h - 80, bw, "Free space", NULL);
	ui.power = stat_box(t, 30 + bw, h - 80, bw, "Power", NULL);
}

/* Meals tile: the day still to eat (today, or the next catering day once today is done) */
static void build_meals(lv_obj_t *p, int x, int y, int w, int h)
{
	lv_obj_t *t = tile(p, x, y, w, h, DET_DIET);
	ui.meals_title = tile_title(t, "MEALS");
	ui.meals_kcal = text_right(t, font_14, C_MUTED, 20, 22, "");
	for (int i = 0; i < 3; i++) {
		lv_obj_t *b = box(t, 20, 52 + i * 72, w - 40, 64, C_PANEL2, 10);
		ui.meal_dot[i] = box(b, 14, 14, 10, 10, C_MUTED, LV_RADIUS_CIRCLE);
		ui.meal_line[i] = text_clip(b, font_15, C_MUTED, 32, 8, w - 150, "");
		ui.meal_state[i] = text_right(b, font_15, C_MUTED, 14, 8, "");
		ui.meal_name[i] = text_clip(b, font_17, C_TEXT, 32, 32, w - 86, "");
	}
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
	text(t, font_17, C_MUTED, 20, 54, "Spent this month");
	ui.month_out = text(t, font_44, C_TEXT, 20, 76, "–");
	ui.top_month = text_clip(t, font_15, C_MUTED, 20, 134, w - 40, "");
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
	lv_obj_t *go = button(t, font_20, "Practice", practice_clicked);
	lv_obj_set_pos(go, 20, 52 + TILE_SONGS * 64);
	lv_obj_set_size(go, w - 40, 56);
}

static lv_obj_t *build_pills(lv_obj_t *p, int x, int y, int w)
{
	lv_obj_t *r = row(p, 12);
	lv_obj_set_pos(r, x, y);
	lv_obj_set_width(r, w);
	lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_row(r, 12, 0);
	/* first, and only while Pandora has flagged something in the last day */
	ui.alerts = pill(r, 46, &ui.alerts_dot, DET_ALERTS);
	lv_obj_add_flag(lv_obj_get_parent(ui.alerts), LV_OBJ_FLAG_HIDDEN);
	ui.talk = pill(r, 46, &ui.talk_dot, DET_TALK);
	lv_label_set_text(ui.talk, "Talk");
	ui.pandora = pill(r, 46, NULL, DET_PANDORA);
	ui.lotto = pill(r, 46, NULL, DET_LOTTO);
	ui.receipts = pill(r, 46, NULL, DET_RECEIPTS);
	ui.devices = pill(r, 46, NULL, DET_DEVICES);
	ui.claude = pill(r, 46, NULL, DET_CLAUDE); /* lowest priority: last */
	ui.pills = r;
	ui.pills_y = y;
	return r;
}

/* Diet tile: rebuilt on every refresh because the number of days/meals can change */
static void fill_diet(void)
{
	lv_obj_t *t = ui.diet_card;
	if (!t) {
		return;
	}
	/* Rebuilding is costly (and stutters a scroll): skip when the menu has not changed */
	static uint32_t last_hash;
	static lv_obj_t *last_card;
	const cJSON *dd = doc(SRC_DIET);
	char *js = dd ? cJSON_PrintUnformatted(dd) : NULL;
	uint32_t hash = 2166136261u;
	for (const char *c = js ? js : ""; *c; c++) {
		hash = (hash ^ (uint8_t)*c) * 16777619u;
	}
	cJSON_free(js);
	if (t == last_card && hash == last_hash) {
		return;
	}
	last_card = t;
	last_hash = hash;
	lv_obj_clean(t);
	int w = ui.diet_w;
	tile_title(t, "DIET");
	const cJSON *d = doc(SRC_DIET);
	if (!d) {
		text_clip(t, font_17, C_MUTED, 20, 56, w - 40, "No menu yet (the Pi does not publish diet.json).");
		lv_obj_set_height(t, 100);
		return;
	}
	char buf[96];
	snprintf(buf, sizeof buf, "catering until %s · updated %s", jstr(d, "end"), jstr(d, "updated"));
	text_right(t, font_14, C_MUTED, 20, 22, buf);

	const cJSON *days = cJSON_GetObjectItem(d, "days");
	int n = cJSON_GetArraySize(days);
	int cols = ui.landscape && n > 1 ? 2 : 1;
	int bw = (w - 40 - (cols - 1) * GAP) / cols;
	int block_h = 0, i = 0;
	const cJSON *day;
	cJSON_ArrayForEach(day, days)
	{
		int bx = 20 + (i % cols) * (bw + GAP);
		int by = 58 + (i / cols) * (block_h + GAP);
		day_title(day, buf, sizeof buf);
		text(t, font_20, C_TEXT, bx, by, buf);
		int my = by + 34;
		const cJSON *m;
		cJSON_ArrayForEach(m, cJSON_GetObjectItem(day, "meals"))
		{
			lv_obj_t *b = box(t, bx, my, bw, 92, C_PANEL2, 10);
			const char *status = jstr(m, "status");
			box(b, 14, 16, 10, 10, meal_color(status), LV_RADIUS_CIRCLE);
			char line[80];
			double kcal = jnum(m, "kcal", 0);
			snprintf(line, sizeof line, kcal > 0 ? "%s · %s · %.0f kcal" : "%s · %s", jstr(m, "time"),
			         jstr(m, "meal"), kcal);
			text(b, font_15, C_MUTED, 32, 10, line);
			text_right(b, font_15, meal_color(status), 14, 10, meal_status_text(status));
			lv_obj_t *name = text(b, font_17, C_TEXT, 32, 34, *jstr(m, "name") ? jstr(m, "name") : "(dish unknown)");
			lv_obj_set_size(name, bw - 46, 46);
			lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
			my += 100;
		}
		block_h = my - by;
		i++;
	}
	int rows = (n + cols - 1) / cols;
	lv_obj_set_height(t, 58 + rows * block_h + (rows - 1) * GAP + 12);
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

static void open_camera_async(void *arg)
{
	open_detail(DET_CAMERA);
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

/* "Camera: ..." row in the Tab5 details opens the camera panel */
static void cam_row_cb(lv_event_t *e)
{
	lv_async_call(open_camera_async, NULL);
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
	d_table(doc(SRC_FINANCE), t, sizeof t / sizeof t[0]);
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
	}
}

static void detail_pandora(void)
{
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
		d_kv(jstr(it, "name"), buf);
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
	lv_obj_set_style_text_color(l, primary ? lv_color_hex(0x0b1220) : C_TEXT, 0);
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
	if (strcmp(lv_label_get_text(label), s) != 0) {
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
		                            t.mic ? lv_color_white() : t.incoming ? C_MUTED : lv_color_hex(0x0b1220), 0);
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

static void detail_device(void)
{
	char buf[160];
	/* Camera row: opens the camera panel (lock / unlock) */
	bool locked = camera_blocked();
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
	lv_obj_add_event_cb(b, cam_row_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_t *l = lv_label_create(b);
	lv_obj_set_style_text_font(l, font_20, 0);
	lv_obj_set_style_text_color(l, C_TEXT, 0);
	lv_label_set_text(l, locked ? "Camera: locked  ›" : "Camera: unlocked  ›");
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
		if (!s_docs->ok_at[i]) {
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

static const char *const DETAIL_TITLE[] = {
	[DET_DEVICE] = "This Tab5",     [DET_SOURCES] = "Data from homepi", [DET_WEATHER] = "Weather",
	[DET_PI] = "Raspberry Pi",      [DET_CLAUDE] = "Claude",            [DET_BUDGET] = "Budget",
	[DET_PIANO] = "Piano songs",    [DET_PANDORA] = "Pandora",          [DET_LOTTO] = "Lotto",
	[DET_RECEIPTS] = "Receipts",    [DET_DEVICES] = "Devices on the LAN", [DET_DIET] = "Diet", [DET_CAMERA] = "Camera", [DET_ALERTS] = "Alerts",
	[DET_TALK] = "Talk",
};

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

	text(panel, font_26, C_TEXT, 28, 22, DETAIL_TITLE[d]);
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
	default: break;
	}
	ESP_LOGI(TAG, "opened details: %s", DETAIL_TITLE[d]);
}

/* ======================= layout ======================= */

static void build(void)
{
	lv_obj_t *scr = lv_screen_active();
	lv_obj_clean(scr);
	s_overlay = NULL;
	memset(&s_talk, 0, sizeof s_talk);
	memset(&ui, 0, sizeof ui);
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
	build_header(W);

	lv_obj_t *c = s_content;
	int x0 = MARGIN, y0 = 18, cw = W - 2 * MARGIN, pills_y;
	if (ui.landscape) {
		int col = (cw - 2 * GAP) / 3, x1 = x0 + col + GAP, x2 = x1 + col + GAP;
		build_clock(c, x0, y0, col, 236);
		build_weather(c, x0, y0 + 252, col, 300);
		build_pi(c, x1, y0, col, 285);
		build_meals(c, x2, y0, col, 285);
		build_budget(c, x1, y0 + 301, col, 251);
		build_piano(c, x2, y0 + 301, col, 251);
		pills_y = y0 + 568;
	} else {
		int col = (cw - GAP) / 2, x1 = x0 + col + GAP;
		build_clock(c, x0, y0, cw, 236);
		build_weather(c, x0, y0 + 252, cw, 220);
		build_pi(c, x0, y0 + 488, col, 285);
		build_meals(c, x1, y0 + 488, col, 285);
		build_budget(c, x0, y0 + 789, col, 251);
		build_piano(c, x1, y0 + 789, col, 251);
		pills_y = y0 + 1056;
	}
	lv_obj_t *pills = build_pills(c, x0, pills_y, cw);
	lv_obj_update_layout(c);
	int pills_h = lv_obj_get_height(pills);
	ui.diet_x = x0;
	ui.diet_y = pills_y + pills_h + GAP;
	ui.diet_w = cw;
	ui.diet_card = tile(c, x0, ui.diet_y, cw, 100, DET_DIET);
	practice_rebuild(); /* covers the dashboard while it is open */
}

/* ======================= refresh ======================= */

static void refresh_tiles(void)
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
		set_dot(ui.containers_dot, cJSON_GetArraySize(cJSON_GetObjectItem(s, "stopped")) > 0 ? C_BAD : C_OK);
		snprintf(buf, sizeof buf, "updated %s", jstr(s, "updated"));
		set(ui.updated, buf);

		const char *sky = jstr(s, "weather_sky");
		lv_label_set_text(ui.weather_icon, weather_symbol(sky));
		strlcpy(buf, jstr(s, "weather_temp"), sizeof buf); /* "0–3 °C (14:00: 2°)" */
		char detail[64] = "";
		char *paren = strstr(buf, " (");
		if (paren) {
			*paren = '\0';
			strlcpy(detail, paren + 2, sizeof detail);
			char *close = strrchr(detail, ')');
			if (close) *close = '\0';
		}
		set(ui.weather_temp, buf);
		snprintf(buf, sizeof buf, "%s%s%s", sky, *detail ? " · " : "", detail);
		set(ui.weather_sub, buf);
		set(ui.rain, jstr(s, "weather_rain"));
		set(ui.rain_hours, jstr(s, "weather_rain_hours"));
		set(ui.wind, jstr(s, "weather_wind"));
		set(ui.sun, jstr(s, "weather_sun"));

		snprintf(buf, sizeof buf, "up %s", jstr(s, "uptime")); /* keep "2 weeks, 6 days" */
		char *comma = strchr(buf, ',');
		if (comma && (comma = strchr(comma + 1, ','))) *comma = '\0';
		set(ui.uptime, buf);
		double t = jnum(s, "temp", 0);
		lv_label_set_text_fmt(ui.temp, "%.0f °C", t);
		lv_bar_set_value(ui.temp_bar, (int)(t * 100 / 85), LV_ANIM_OFF);
		lv_obj_set_style_bg_color(ui.temp_bar, t < 60 ? C_OK : t < 70 ? C_WARN : C_BAD, LV_PART_INDICATOR);
		set(ui.disk, jstr(s, "disk_free"));
		set(ui.power, jstr(s, "power"));
		lv_obj_set_style_text_color(ui.power, strcmp(jstr(s, "power"), "OK") == 0 ? C_OK : C_BAD, 0);

		snprintf(buf, sizeof buf, "Claude · session %s · week %s", jstr(s, "claude_5h_left"),
		         jstr(s, "claude_week_left"));
		set(ui.claude, buf);

		int sent = (int)jnum(s, "sent_today", 0), rem = (int)jnum(s, "reminders", 0);
		snprintf(buf, sizeof buf, "Pandora · %d sent today", sent);
		if (rem > 0) {
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " · %d reminder%s", rem, rem == 1 ? "" : "s");
		}
		set(ui.pandora, buf);
	}

	const cJSON *q = doc(SRC_QUICK);
	if (q) {
		lv_bar_set_value(ui.cpu_bar, (int)jnum(q, "cpu", 0), LV_ANIM_OFF);
		lv_label_set_text_fmt(ui.cpu, "%.0f %%", jnum(q, "cpu", 0));
		lv_bar_set_value(ui.mem_bar, (int)jnum(q, "mem", 0), LV_ANIM_OFF);
		lv_label_set_text_fmt(ui.mem, "%.0f %%", jnum(q, "mem", 0));
	}

	const cJSON *fc = doc(SRC_FORECAST);
	int i0 = forecast_now_index(fc);
	if (i0 >= 0) {
		const cJSON *h = cJSON_GetObjectItem(fc, "hourly");
		buf[0] = '\0';
		for (int i = i0 + 1; i <= i0 + 4; i++) {
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "%s%.5s %d°", i > i0 + 1 ? " · " : "",
			         arr_str(h, "time", i) + 11, deg(arr_num(h, "temperature_2m", i)));
		}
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
		set(ui.top_month, jstr(f, "top_month"));
		set(ui.last_month, jstr(f, "last_month_out"));
		if (s_show_balance) {
			set(ui.balance, jstr(f, "balance"));
		}
	}

	const cJSON *l = doc(SRC_LOTTO);
	if (l) {
		strlcpy(buf, jstr(l, "next_lotto"), sizeof buf);
		char *paren = strstr(buf, " (");
		if (paren) *paren = '\0';
		char line[224];
		snprintf(line, sizeof line, "Lotto · %s", buf);
		set(ui.lotto, line);
	}
	/* Alerts: notifications.json {"items":[{"when","level","text"}...]}, newest first, last 24 h */
	const cJSON *al = doc(SRC_ALERTS);
	int n_alerts = al ? cJSON_GetArraySize(cJSON_GetObjectItem(al, "items")) : 0;
	if (n_alerts > 0) {
		int worst = 0; /* 0 info, 1 warn, 2 bad */
		const cJSON *it;
		cJSON_ArrayForEach(it, cJSON_GetObjectItem(al, "items"))
		{
			const char *lv = jstr(it, "level");
			worst = strcmp(lv, "bad") == 0 ? 2 : (strcmp(lv, "warn") == 0 && worst < 1 ? 1 : worst);
		}
		const cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItem(al, "items"), 0);
		snprintf(buf, sizeof buf, "%d alert%s · %s", n_alerts, n_alerts == 1 ? "" : "s", jstr(first, "text"));
		set(ui.alerts, buf);
		set_dot(ui.alerts_dot, worst == 2 ? C_BAD : worst == 1 ? C_WARN : C_ACCENT);
		lv_obj_remove_flag(lv_obj_get_parent(ui.alerts), LV_OBJ_FLAG_HIDDEN);
	} else if (ui.alerts) {
		lv_obj_add_flag(lv_obj_get_parent(ui.alerts), LV_OBJ_FLAG_HIDDEN);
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

	/* Meals tile: today until everything is eaten, then the next catering day */
	const cJSON *d = doc(SRC_DIET), *show = NULL, *day;
	cJSON_ArrayForEach(day, cJSON_GetObjectItem(d, "days"))
	{
		const cJSON *m;
		bool open = false;
		cJSON_ArrayForEach(m, cJSON_GetObjectItem(day, "meals")) open |= strcmp(jstr(m, "status"), "done") != 0;
		if (!show && open && cJSON_IsTrue(cJSON_GetObjectItem(day, "catering"))) {
			show = day;
		}
	}
	if (!d) {
		set(ui.meals_title, "MEALS");
		lv_label_set_text(ui.meal_name[0], "No menu yet");
	} else if (!show) {
		set(ui.meals_title, "MEALS");
		lv_label_set_text(ui.meal_name[0], "All eaten, no catering next");
	} else {
		bool today = cJSON_IsTrue(cJSON_GetObjectItem(show, "today"));
		snprintf(buf, sizeof buf, "MEALS · %s", today ? "TODAY" : jstr(show, "date"));
		set(ui.meals_title, buf);
		snprintf(buf, sizeof buf, "%.0f kcal", jnum(show, "kcal", 0));
		set(ui.meals_kcal, buf);
		int i = 0;
		const cJSON *m;
		cJSON_ArrayForEach(m, cJSON_GetObjectItem(show, "meals"))
		{
			if (i >= 3) break;
			const char *st = jstr(m, "status");
			set_dot(ui.meal_dot[i], meal_color(st));
			snprintf(buf, sizeof buf, "%s · %s · %.0f kcal", jstr(m, "time"), jstr(m, "meal"), jnum(m, "kcal", 0));
			lv_label_set_text(ui.meal_line[i], buf);
			lv_label_set_text(ui.meal_state[i], meal_status_text(st));
			lv_obj_set_style_text_color(ui.meal_state[i], meal_color(st), 0);
			lv_label_set_text(ui.meal_name[i], *jstr(m, "name") ? jstr(m, "name") : "(dish unknown)");
			lv_obj_set_style_text_color(ui.meal_name[i], strcmp(st, "done") == 0 ? C_MUTED : C_TEXT, 0);
			i++;
		}
	}
	/* The pills wrap onto more lines once their text arrives: keep the diet card below them */
	if (ui.pills && ui.diet_card) {
		lv_obj_update_layout(ui.pills);
		ui.diet_y = ui.pills_y + lv_obj_get_height(ui.pills) + GAP;
		lv_obj_set_y(ui.diet_card, ui.diet_y);
	}
	fill_diet();
}

/* ======================= clock, rotation, remote ======================= */

static void apply_rotation(int deg)
{
	static const lv_display_rotation_t rot[] = {LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90,
	                                            LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270};
	detail_t open = s_detail;
	s_rot = deg;
	lv_display_set_rotation(s_disp, rot[deg / 90]);
	build();
	refresh_tiles();
	if (open != DET_NONE) {
		bool opened_itself = s_talk_auto;
		open_detail(open);
		s_talk_auto = opened_itself;
	}
	ESP_LOGI(TAG, "screen rotated to %d°", deg);
}

/* On battery the backlight goes off after SCREEN_OFF_SECONDS without a touch. The display itself keeps running, so
 * a tap brings the picture back at once. Not on power, nor while the camera is watched (its red warning must be
 * seen), someone talks or the practice screen is open; those also bring the light back. LVGL task only. */
static volatile bool s_dark;
static uint32_t s_needed_at; /* last time there was a reason to stay on other than a touch (lv_tick) */

static void screen_dark(bool dark, const char *why)
{
	if (dark == s_dark) {
		return;
	}
	int lit = s_lit > 0 ? s_lit : BRIGHTNESS_DAY;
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

static void screen_off_update(void)
{
	talk_info_t tk = talk_info();
	const char *why = battery_info().state != BATT_DISCHARGING ? "on power"
	                  : camera_live() && !camera_blocked()      ? "camera"
	                  : tk.mic || tk.incoming                   ? "talk"
	                  : practice_active()                       ? "practice"
	                                                            : NULL;
	if (why) {
		s_needed_at = lv_tick_get();
		screen_dark(false, why);
	} else if (!s_dark && lv_tick_elaps(s_needed_at) > SCREEN_OFF_SECONDS * 1000 &&
	           lv_display_get_inactive_time(s_disp) > SCREEN_OFF_SECONDS * 1000) {
		screen_dark(true, "not used");
	}
}

bool ui_screen_dark(void)
{
	return s_dark;
}

static void tick(lv_timer_t *t)
{
	screen_off_update();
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

	struct tm tm;
	if (time_ok(&tm)) {
		lv_label_set_text_fmt(ui.clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
		lv_label_set_text_fmt(ui.date, "%s, %d %s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
		int want_b = (tm.tm_hour >= NIGHT_FROM_HOUR || tm.tm_hour < NIGHT_TO_HOUR) ? BRIGHTNESS_NIGHT : BRIGHTNESS_DAY;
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

	time_t now = time(NULL), at = s_docs->ok_at[SRC_STATUS];
	if (!at) {
		set_dot(ui.pi_dot, C_WARN);
		lv_label_set_text(ui.pi, "homepi…");
	} else if (now - at <= 3 * REFRESH_SECONDS) {
		set_dot(ui.pi_dot, C_OK);
		lv_label_set_text(ui.pi, "homepi");
	} else {
		set_dot(ui.pi_dot, C_BAD);
		lv_label_set_text(ui.pi, "homepi offline");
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
	return lv_screen_active();
}

void ui_scroll_by(int dy)
{
	s_scroll_by += dy;
}

void ui_scroll_to(int y)
{
	s_scroll_req = y < 0 ? 0 : y;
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

	apply_rotation(s_rot);
	cam_warning_build();
	lv_timer_create(tick, 500, NULL);
	lv_timer_create(talk_tick, 100, NULL);
	tick(NULL);
}

void ui_refresh(void)
{
	refresh_tiles();
}
