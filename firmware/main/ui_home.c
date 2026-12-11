#include "ui_home.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "fonts.h"
#include "lvgl.h"
#include "wifi.h"

/* Colours from the design mockup */
#define C_BG     lv_color_hex(0x0f1218)
#define C_PANEL  lv_color_hex(0x171b23)
#define C_PANEL2 lv_color_hex(0x1e2430)
#define C_LINE   lv_color_hex(0x2a3140)
#define C_TEXT   lv_color_hex(0xe8ecf3)
#define C_MUTED  lv_color_hex(0x8b94a7)
#define C_ACCENT lv_color_hex(0x4cc2ff)
#define C_OK     lv_color_hex(0x4fd18b)
#define C_WARN   lv_color_hex(0xffc24c)
#define C_BAD    lv_color_hex(0xff5d6c)

static const char *const MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                                     "July",    "August",   "September", "October", "November", "December"};
static const char *const DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

static struct {
	/* header */
	lv_obj_t *containers_dot, *containers, *updated, *wifi_dot, *wifi, *pi_dot, *pi;
	/* clock + weather */
	lv_obj_t *clock, *date, *weather_icon, *weather_temp, *weather_sub, *rain, *rain_hours, *wind, *sun;
	/* Raspberry Pi */
	lv_obj_t *uptime, *cpu_bar, *cpu, *mem_bar, *mem, *temp_bar, *temp, *disk, *power;
	/* Claude */
	lv_obj_t *claude_title, *claude_pace, *arc_5h, *pct_5h, *reset_5h, *arc_week, *pct_week, *reset_week;
	/* budget */
	lv_obj_t *budget_title, *fin_updated, *month_out, *top_month, *last_month, *balance;
	/* piano */
	lv_obj_t *song_count, *song_title[HOMEPI_SONGS_SHOWN], *song_meta[HOMEPI_SONGS_SHOWN];
	/* bottom */
	lv_obj_t *pandora, *lotto, *receipts, *devices;
} ui;

static char s_balance[32];
static bool s_show_balance;
static time_t s_fetched;
static int s_brightness = -1;

/* ---------- widget helpers ---------- */

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t bg, int radius)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_color(o, bg, 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(o, radius, 0);
	lv_obj_set_style_border_color(o, C_LINE, 0);
	lv_obj_set_style_border_width(o, 1, 0);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	return o;
}

static lv_obj_t *card(int x, int y, int w, int h)
{
	return box(lv_screen_active(), x, y, w, h, C_PANEL, 14);
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x, int y, const char *t)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, t);
	lv_obj_set_pos(l, x, y);
	return l;
}

static lv_obj_t *text_right(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x_from_right, int y,
                            const char *t)
{
	lv_obj_t *l = text(parent, font, color, 0, 0, t);
	lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -x_from_right, y);
	return l;
}

/* Text that ends in "..." when longer than width */
static lv_obj_t *text_clip(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x, int y, int width,
                           const char *t)
{
	lv_obj_t *l = text(parent, font, color, x, y, t);
	lv_obj_set_width(l, width);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
	return l;
}

static lv_obj_t *card_title(lv_obj_t *card, const char *t)
{
	lv_obj_t *l = text(card, font_15, C_MUTED, 20, 20, t);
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
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	return o;
}

/* Rounded pill: optional coloured dot + text. Returns the label. */
static lv_obj_t *pill(lv_obj_t *parent, int height, lv_obj_t **dot_out)
{
	lv_obj_t *p = row(parent, 8);
	lv_obj_set_height(p, height);
	lv_obj_set_style_pad_hor(p, 16, 0);
	lv_obj_set_style_radius(p, height / 2, 0);
	lv_obj_set_style_bg_color(p, C_PANEL2, 0);
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(p, C_LINE, 0);
	lv_obj_set_style_border_width(p, 1, 0);
	if (dot_out) {
		lv_obj_t *dot = lv_obj_create(p);
		lv_obj_remove_style_all(dot);
		lv_obj_set_size(dot, 10, 10);
		lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_color(dot, C_MUTED, 0);
		lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
		*dot_out = dot;
	}
	lv_obj_t *l = lv_label_create(p);
	lv_obj_set_style_text_font(l, font_17, 0);
	lv_obj_set_style_text_color(l, C_TEXT, 0);
	lv_label_set_text(l, "…");
	return l;
}

static void set_dot(lv_obj_t *dot, lv_color_t c)
{
	lv_obj_set_style_bg_color(dot, c, 0);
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
	return b;
}

static lv_obj_t *ring(lv_obj_t *parent, int x, int y, lv_color_t color, lv_obj_t **pct_out)
{
	lv_obj_t *a = lv_arc_create(parent);
	lv_obj_set_pos(a, x, y);
	lv_obj_set_size(a, 104, 104);
	lv_arc_set_rotation(a, 270);
	lv_arc_set_bg_angles(a, 0, 360);
	lv_arc_set_range(a, 0, 100);
	lv_arc_set_value(a, 0);
	lv_obj_remove_style(a, NULL, LV_PART_KNOB);
	lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_style_pad_all(a, 0, 0);
	lv_obj_set_style_arc_width(a, 14, LV_PART_MAIN);
	lv_obj_set_style_arc_width(a, 14, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(a, C_PANEL2, LV_PART_MAIN);
	lv_obj_set_style_arc_color(a, color, LV_PART_INDICATOR);
	lv_obj_set_style_arc_rounded(a, false, LV_PART_INDICATOR);
	lv_obj_t *pct = text(a, font_26, C_TEXT, 0, 0, "–");
	lv_obj_center(pct);
	*pct_out = pct;
	return a;
}

/* Small rounded box with a caption and a value (returns the value label) */
static lv_obj_t *stat_box(lv_obj_t *parent, int x, int y, int w, const char *caption, lv_obj_t **box_out)
{
	lv_obj_t *b = box(parent, x, y, w, 60, C_PANEL2, 10);
	lv_obj_set_style_border_width(b, 0, 0);
	text(b, font_14, C_MUTED, 12, 8, caption);
	if (box_out) {
		*box_out = b;
	}
	return text(b, font_20, C_TEXT, 12, 28, "–");
}

static void set(lv_obj_t *label, const char *s)
{
	lv_label_set_text(label, (s && *s) ? s : "–");
}

/* ---------- clock, status pills and backlight (once a second) ---------- */

static void tick(lv_timer_t *t)
{
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	bool time_ok = tm.tm_year >= 124; /* NTP has set the clock */

	if (time_ok) {
		lv_label_set_text_fmt(ui.clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
		lv_label_set_text_fmt(ui.date, "%s, %d %s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);

		int want = (tm.tm_hour >= NIGHT_FROM_HOUR || tm.tm_hour < NIGHT_TO_HOUR) ? BRIGHTNESS_NIGHT : BRIGHTNESS_DAY;
		if (want != s_brightness) {
			bsp_display_brightness_set(want);
			s_brightness = want;
		}
	}

	switch (tab5_wifi_state()) {
	case WIFI_STATE_CONNECTED:
		set_dot(ui.wifi_dot, C_OK);
		lv_label_set_text(ui.wifi, "Wi-Fi");
		break;
	case WIFI_STATE_CONNECTING:
		set_dot(ui.wifi_dot, C_WARN);
		lv_label_set_text(ui.wifi, "Wi-Fi connecting…");
		break;
	case WIFI_STATE_NOT_SET_UP:
		set_dot(ui.wifi_dot, C_BAD);
		lv_label_set_text(ui.wifi, "Wi-Fi not set up");
		break;
	case WIFI_STATE_FAILED:
		set_dot(ui.wifi_dot, C_BAD);
		lv_label_set_text(ui.wifi, "Wi-Fi chip error");
		break;
	default:
		set_dot(ui.wifi_dot, C_MUTED);
		lv_label_set_text(ui.wifi, "Wi-Fi off");
	}

	if (s_fetched == 0) {
		set_dot(ui.pi_dot, C_WARN);
		lv_label_set_text(ui.pi, "homepi…");
	} else if (now - s_fetched <= 3 * REFRESH_SECONDS) {
		set_dot(ui.pi_dot, C_OK);
		lv_label_set_text(ui.pi, "homepi");
	} else {
		set_dot(ui.pi_dot, C_BAD);
		lv_label_set_text(ui.pi, "homepi offline");
	}
}

static void balance_clicked(lv_event_t *e)
{
	s_show_balance = !s_show_balance;
	set(ui.balance, s_show_balance ? s_balance : "• • • • •");
}

/* ---------- build ---------- */

void ui_home_create(void)
{
	lv_obj_t *scr = lv_screen_active();
	lv_obj_set_style_bg_color(scr, C_BG, 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

	/* Header */
	lv_obj_t *hdr = box(scr, 0, 0, 1280, 64, C_PANEL, 0);
	lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_t *left = row(hdr, 14);
	lv_obj_align(left, LV_ALIGN_LEFT_MID, 20, 0);
	text(left, font_22, C_TEXT, 0, 0, "homepi");
	ui.containers = pill(left, 40, &ui.containers_dot);
	ui.updated = text(left, font_15, C_MUTED, 0, 0, "");
	lv_obj_t *right = row(hdr, 10);
	lv_obj_align(right, LV_ALIGN_RIGHT_MID, -20, 0);
	ui.wifi = pill(right, 40, &ui.wifi_dot);
	ui.pi = pill(right, 40, &ui.pi_dot);

	/* Clock + weather (left column) */
	lv_obj_t *c = card(20, 82, 420, 552);
	ui.clock = text(c, font_clock, C_TEXT, 14, 0, "--:--");
	ui.date = text(c, font_22, C_MUTED, 22, 180, "waiting for the time…");
	lv_obj_t *line = box(c, 20, 318, 380, 1, C_LINE, 0);
	lv_obj_set_style_border_width(line, 0, 0);
	ui.weather_icon = text(c, font_symbols, C_TEXT, 20, 338, "");
	ui.weather_temp = text(c, font_34, C_TEXT, 96, 338, "–");
	ui.weather_sub = text_clip(c, font_15, C_MUTED, 98, 382, 300, "");
	text(c, font_15, C_MUTED, 20, 428, "Rain");
	ui.rain = text_clip(c, font_20, C_TEXT, 20, 450, 190, "–");
	text(c, font_15, C_MUTED, 218, 428, "Rain hours");
	ui.rain_hours = text_clip(c, font_20, C_TEXT, 218, 450, 190, "–");
	text(c, font_15, C_MUTED, 20, 488, "Wind");
	ui.wind = text_clip(c, font_20, C_TEXT, 20, 510, 190, "–");
	text(c, font_15, C_MUTED, 218, 488, "Sun");
	ui.sun = text_clip(c, font_20, C_TEXT, 218, 510, 190, "–");

	/* Raspberry Pi */
	c = card(456, 82, 394, 285);
	card_title(c, "RASPBERRY PI");
	ui.uptime = text_right(c, font_14, C_MUTED, 20, 22, "");
	const char *names[] = {"CPU", "Memory", "Temp"};
	lv_obj_t **bars[] = {&ui.cpu_bar, &ui.mem_bar, &ui.temp_bar};
	lv_obj_t **vals[] = {&ui.cpu, &ui.mem, &ui.temp};
	for (int i = 0; i < 3; i++) {
		int y = 58 + i * 34;
		text(c, font_17, C_TEXT, 20, y, names[i]);
		*bars[i] = bar(c, 128, y + 6, 160);
		*vals[i] = text_right(c, font_17, C_TEXT, 20, y, "–");
	}
	ui.disk = stat_box(c, 20, 205, 172, "Free space", NULL);
	ui.power = stat_box(c, 202, 205, 172, "Power", NULL);

	/* Claude */
	c = card(866, 82, 394, 285);
	ui.claude_title = card_title(c, "CLAUDE");
	ui.claude_pace = text_right(c, font_14, C_MUTED, 20, 22, "");
	ui.arc_5h = ring(c, 20, 52, C_ACCENT, &ui.pct_5h);
	text(c, font_15, C_MUTED, 146, 74, "Session left");
	ui.reset_5h = text_clip(c, font_20, C_TEXT, 146, 96, 230, "–");
	ui.arc_week = ring(c, 20, 166, C_OK, &ui.pct_week);
	text(c, font_15, C_MUTED, 146, 188, "Weekly left");
	ui.reset_week = text_clip(c, font_20, C_TEXT, 146, 210, 230, "–");

	/* Budget */
	c = card(456, 384, 394, 250);
	ui.budget_title = card_title(c, "BUDGET");
	ui.fin_updated = text_right(c, font_14, C_MUTED, 20, 22, "");
	text(c, font_17, C_MUTED, 20, 54, "Spent this month");
	ui.month_out = text(c, font_44, C_TEXT, 20, 76, "–");
	ui.top_month = text_clip(c, font_15, C_MUTED, 20, 134, 354, "");
	ui.last_month = stat_box(c, 20, 170, 172, "Last month", NULL);
	lv_obj_t *bal_box;
	ui.balance = stat_box(c, 202, 170, 172, "Balance · tap to show", &bal_box);
	lv_label_set_text(ui.balance, "• • • • •");
	lv_obj_add_flag(bal_box, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(bal_box, balance_clicked, LV_EVENT_CLICKED, NULL);

	/* Piano songs */
	c = card(866, 384, 394, 250);
	card_title(c, "PIANO");
	ui.song_count = text_right(c, font_14, C_MUTED, 20, 22, "");
	for (int i = 0; i < HOMEPI_SONGS_SHOWN; i++) {
		lv_obj_t *b = box(c, 20, 52 + i * 64, 354, 56, C_PANEL2, 10);
		lv_obj_set_style_border_width(b, 0, 0);
		ui.song_title[i] = text_clip(b, font_17, C_TEXT, 14, 7, 326, "");
		ui.song_meta[i] = text_clip(b, font_14, C_MUTED, 14, 31, 326, "");
	}

	/* Bottom pills */
	lv_obj_t *bottom = row(scr, 12);
	lv_obj_set_pos(bottom, 20, 652);
	ui.pandora = pill(bottom, 46, NULL);
	ui.lotto = pill(bottom, 46, NULL);
	ui.receipts = pill(bottom, 46, NULL);
	ui.devices = pill(bottom, 46, NULL);

	lv_timer_create(tick, 1000, NULL);
	tick(NULL);
}

/* ---------- data ---------- */

static const char *weather_symbol(const char *sky)
{
	if (strstr(sky, "burz")) return "⚡";
	if (strstr(sky, "śnie")) return "❄";
	if (strstr(sky, "deszcz") || strstr(sky, "ulew") || strstr(sky, "mżaw")) return "☂";
	if (strstr(sky, "bezchmur")) return "☀";
	if (*sky) return "☁";
	return "";
}

void ui_home_update(const homepi_data_t *d)
{
	char buf[192];

	if (d->have_status) {
		s_fetched = d->fetched;
		set(ui.containers, d->containers);
		set_dot(ui.containers_dot, d->containers_stopped ? C_BAD : C_OK);
		lv_label_set_text_fmt(ui.updated, "updated %s", d->updated);

		/* weather: "0–3 °C (14:00: 2°)" -> big "0–3 °C", small "śnieg · 14:00: 2°" */
		lv_label_set_text(ui.weather_icon, weather_symbol(d->sky));
		strlcpy(buf, d->weather_temp, sizeof buf);
		char *paren = strstr(buf, " (");
		char detail[64] = "";
		if (paren) {
			*paren = '\0';
			strlcpy(detail, paren + 2, sizeof detail);
			char *close = strrchr(detail, ')');
			if (close) *close = '\0';
		}
		set(ui.weather_temp, buf);
		snprintf(buf, sizeof buf, "%s%s%s", d->sky, *detail ? " · " : "", detail);
		set(ui.weather_sub, buf);
		set(ui.rain, d->rain);
		set(ui.rain_hours, d->rain_hours);
		set(ui.wind, d->wind);
		set(ui.sun, d->sun);

		/* "2 weeks, 6 days, 2 hours, 40 minutes" -> "up 2 weeks, 6 days" */
		strlcpy(buf + 3, d->uptime, sizeof buf - 3);
		memcpy(buf, "up ", 3);
		char *comma = strchr(buf, ',');
		if (comma && (comma = strchr(comma + 1, ','))) *comma = '\0';
		set(ui.uptime, buf);
		float t = strtof(d->temp, NULL);
		lv_label_set_text_fmt(ui.temp, "%.0f °C", t);
		lv_bar_set_value(ui.temp_bar, (int)(t * 100 / 85), LV_ANIM_OFF);
		lv_obj_set_style_bg_color(ui.temp_bar, t < 60 ? C_OK : t < 70 ? C_WARN : C_BAD, LV_PART_INDICATOR);
		set(ui.disk, d->disk_free);
		set(ui.power, d->power);
		lv_obj_set_style_text_color(ui.power, strcmp(d->power, "OK") == 0 ? C_OK : C_BAD, 0);

		strlcpy(buf, *d->claude_plan ? d->claude_plan : "Claude", sizeof buf);
		for (char *p = buf; *p; p++) *p = toupper((unsigned char)*p);
		set(ui.claude_title, buf);
		set(ui.claude_pace, d->claude_week_pace);
		int p5 = atoi(d->claude_5h_left), pw = atoi(d->claude_week_left);
		lv_arc_set_value(ui.arc_5h, p5);
		lv_label_set_text_fmt(ui.pct_5h, "%d%%", p5);
		lv_arc_set_value(ui.arc_week, pw);
		lv_label_set_text_fmt(ui.pct_week, "%d%%", pw);
		snprintf(buf, sizeof buf, "resets %s", d->claude_5h_reset);
		set(ui.reset_5h, buf);
		snprintf(buf, sizeof buf, "resets %s", d->claude_week_reset);
		set(ui.reset_week, buf);

		snprintf(buf, sizeof buf, "Pandora · %d sent today", d->sent_today);
		if (d->reminders > 0) {
			snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " · %d reminder%s", d->reminders,
			         d->reminders == 1 ? "" : "s");
		}
		set(ui.pandora, buf);
	}

	if (d->have_glances) {
		lv_bar_set_value(ui.cpu_bar, (int)d->cpu, LV_ANIM_OFF);
		lv_label_set_text_fmt(ui.cpu, "%.0f %%", d->cpu);
		lv_bar_set_value(ui.mem_bar, (int)d->mem, LV_ANIM_OFF);
		lv_label_set_text_fmt(ui.mem, "%.0f %%", d->mem);
	}

	if (d->have_finance) {
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		strlcpy(buf, "BUDGET · ", sizeof buf);
		if (tm.tm_year >= 124) {
			for (const char *m = MONTHS[tm.tm_mon]; *m; m++) {
				size_t n = strlen(buf);
				buf[n] = toupper((unsigned char)*m);
				buf[n + 1] = '\0';
			}
		} else {
			buf[strlen(buf) - 4] = '\0';
		}
		set(ui.budget_title, buf);
		set(ui.fin_updated, d->fin_updated);
		set(ui.month_out, d->month_out);
		set(ui.top_month, d->top_month);
		set(ui.last_month, d->last_month_out);
		strlcpy(s_balance, d->balance, sizeof s_balance);
		if (s_show_balance) {
			set(ui.balance, s_balance);
		}
	}

	if (d->have_lotto) {
		snprintf(buf, sizeof buf, "Lotto · %s", d->next_lotto);
		set(ui.lotto, buf);
	}
	if (d->have_receipts) {
		snprintf(buf, sizeof buf, "Receipts · waiting: %s", d->receipts_waiting);
		set(ui.receipts, buf);
	}
	if (d->have_devices) {
		snprintf(buf, sizeof buf, "%d devices online", d->devices_online);
		set(ui.devices, buf);
	}

	if (d->have_songs) {
		lv_label_set_text_fmt(ui.song_count, "%d songs", d->song_count);
		for (int i = 0; i < HOMEPI_SONGS_SHOWN; i++) {
			lv_label_set_text(ui.song_title[i], d->songs[i].title);
			lv_label_set_text(ui.song_meta[i], d->songs[i].meta);
		}
	}
}
