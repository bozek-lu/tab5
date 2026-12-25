#include "battery.h"
#include "events.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "bsp/m5stack_tab5.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "esp_timer.h"
#include "camera.h"

static const char *TAG = "battery";

#define INA226_ADDR 0x41
#define SHUNT_OHMS 0.005f
#define CAPACITY_MAH 2000.0f
/* PI4IOE5V6408 expander at 0x44: P0 = Wi-Fi (C6) power, P3 = USB-A 5 V out, P4 = power-off pulse,
 * P5 = quick-charge enable (active low), P6 = charger status (input), P7 = charge enable.
 * Written register by register on purpose: the esp_io_expander driver resets the chip when it is
 * created, which turns every pin into an input with a pull-down and cuts the C6's power (the chip
 * keeps that state across ESP resets, so even older firmware then cannot start Wi-Fi). */
#define EXP_ADDR 0x44
#define EXP_IO_DIR 0x03   /* 1 = output */
#define EXP_OUT_SET 0x05
#define EXP_OUT_H_IM 0x07 /* 1 = output high-impedance */
#define EXP_PULL_EN 0x0B
#define EXP_PULL_SEL 0x0D /* 1 = pull-up */
#define EXP_IN_STA 0x0F
#define P_WIFI (1 << 0)
#define P_USB_5V (1 << 3)
#define P_QC_EN_N (1 << 5)
#define P_CHG_STAT (1 << 6)
#define P_CHG_EN (1 << 7)
/* Which sign of the shunt current means charging; set from a reading on hardware */
#define CHARGE_SIGN (-1.0f)

/* Pack internal resistance (two cells, protection, wiring): the voltage under load is lower by I x R */
#define PACK_OHMS 0.25f
/* Charge counted into the pack reaches it at about this efficiency */
#define CHARGE_EFFICIENCY 0.95f
/* Kept unused at "0%": the pack's protection cuts off before it is really empty */
#define RESERVE_PCT 5

static i2c_master_dev_handle_t s_ina;
static i2c_master_dev_handle_t s_exp;
static SemaphoreHandle_t s_exp_lock; /* the piano and battery tasks both change its registers */
static batt_info_t s_info = {.state = BATT_UNKNOWN, .percent = -1, .minutes = -1, .limit = 100};
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static esp_err_t exp_read(uint8_t reg, uint8_t *v)
{
	return i2c_master_transmit_receive(s_exp, &reg, 1, v, 1, 100);
}

/* Set the bits in `set` and clear those in `clear`, leaving the others alone */
static esp_err_t exp_update(uint8_t reg, uint8_t set, uint8_t clear)
{
	uint8_t v;
	xSemaphoreTake(s_exp_lock, portMAX_DELAY);
	esp_err_t err = exp_read(reg, &v);
	if (err == ESP_OK) {
		uint8_t b[2] = {reg, (uint8_t)((v | set) & ~clear)};
		err = i2c_master_transmit(s_exp, b, 2, 100);
	}
	xSemaphoreGive(s_exp_lock);
	return err;
}

static esp_err_t ina_write(uint8_t reg, uint16_t v)
{
	uint8_t b[3] = {reg, v >> 8, v & 0xff};
	return i2c_master_transmit(s_ina, b, sizeof b, 100);
}

static esp_err_t ina_read(uint8_t reg, int16_t *v)
{
	uint8_t b[2];
	esp_err_t err = i2c_master_transmit_receive(s_ina, &reg, 1, b, 2, 100);
	if (err == ESP_OK) {
		*v = (int16_t)((b[0] << 8) | b[1]);
	}
	return err;
}

/* Rough Li-ion rest curve per cell (V -> %); the pack has two cells */
static int percent_from_volts(float pack)
{
	static const float v[] = {3.00f, 3.50f, 3.65f, 3.70f, 3.74f, 3.77f, 3.80f, 3.84f, 3.90f, 3.97f, 4.05f, 4.115f};
	static const int p[] = {0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
	float cell = pack / 2;
	if (cell <= v[0]) {
		return 0;
	}
	for (int i = 1; i < 12; i++) {
		if (cell < v[i]) {
			return p[i - 1] + (int)((cell - v[i - 1]) / (v[i] - v[i - 1]) * (p[i] - p[i - 1]));
		}
	}
	return 100;
}

/*
 * Coulomb counter: the charge left is counted from the current (2 s steps), not read off the voltage,
 * which sags under load and is steep near full (it made the percentage fall much faster than the real
 * drain). The voltage only gives the starting point (when nothing is saved, or the saved count is far
 * off), corrects the count near empty, and a finished charge sets it to full. Saved in NVS, so a
 * restart or an update keeps it.
 */
static float s_mah = -1;
static int s_saved_pct = -1;
static int64_t s_saved_at;

static void soc_save(void)
{
	int pct = (int)(s_mah / CAPACITY_MAH * 100 + 0.5f);
	int64_t now = esp_timer_get_time();
	if (pct == s_saved_pct && now - s_saved_at < 10LL * 60 * 1000000) {
		return;
	}
	nvs_handle_t h;
	if (nvs_open("battery", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_u32(h, "mah10", (uint32_t)(s_mah * 10));
		nvs_commit(h);
		nvs_close(h);
		s_saved_pct = pct;
		s_saved_at = now;
	}
}

static void soc_start(float volts, float ma)
{
	int from_volts = percent_from_volts(volts - ma / 1000.0f * PACK_OHMS);
	uint32_t saved = 0;
	nvs_handle_t h;
	bool have = false;
	if (nvs_open("battery", NVS_READONLY, &h) == ESP_OK) {
		have = nvs_get_u32(h, "mah10", &saved) == ESP_OK;
		nvs_close(h);
	}
	float saved_mah = saved / 10.0f;
	int saved_pct = (int)(saved_mah / CAPACITY_MAH * 100 + 0.5f);
	/* While charging the voltage reads high: trust the saved count then */
	if (have && (ma > 30 || abs(saved_pct - from_volts) <= 20)) {
		s_mah = saved_mah;
		ESP_LOGI(TAG, "charge left %.0f mAh (%d%%, saved; voltage says %d%%)", s_mah, saved_pct, from_volts);
	} else {
		s_mah = from_volts / 100.0f * CAPACITY_MAH;
		ESP_LOGI(TAG, "charge left %.0f mAh (%d%% from the voltage%s)", s_mah, from_volts,
		         have ? ", saved count was off" : "");
	}
	s_saved_pct = -1;
	soc_save();
}

/* ---------- charge limit ---------- */

static volatile int s_limit = 100;
static bool s_paused; /* battery task only */

void battery_set_limit(int percent)
{
	s_limit = percent;
}

/* Off at the limit, on again BATT_LIMIT_BAND below it. In between it stays as it was; after a restart or a
 * change of the setting that means off, so charging only ever starts at the lower mark. */
static void charge_control(int percent)
{
	static int last_limit = 100;
	int limit = s_limit;
	bool pause = s_paused;
	if (limit >= 100 || percent < 0) {
		pause = false;
		limit = 100;
	} else if (percent >= limit) {
		pause = true;
	} else if (percent <= limit - BATT_LIMIT_BAND) {
		pause = false;
	} else if (limit != last_limit) {
		pause = true;
	}
	last_limit = limit;
	if (pause != s_paused) {
		ESP_LOGI(TAG, "charging %s at %d%% (limit %d%%)", pause ? "paused" : "allowed", percent, limit);
	}
	s_paused = pause;
	/* Compare with the pin itself, so a failed write is tried again */
	uint8_t out;
	if (exp_read(EXP_OUT_SET, &out) == ESP_OK && !(out & P_CHG_EN) != pause) {
		esp_err_t err = exp_update(EXP_OUT_SET, pause ? 0 : P_CHG_EN, pause ? P_CHG_EN : 0);
		if (err != ESP_OK) {
			ESP_LOGW(TAG, "charge enable: %s", esp_err_to_name(err));
		}
	}
}

/* With a limit the pack never gets full, which is what otherwise resets the count, and a sensor offset of 2 mA is
 * 2.4% a day. So while paused on USB power, after half an hour of rest (the voltage is a fair guide then), keep the
 * count within REST_TOLERANCE of what the voltage says. */
#define REST_READINGS 900 /* 2 s each */
#define REST_TOLERANCE 3.0f

static void rest_correct(float ma_avg, float v_avg)
{
	static int rest;
	rest = s_paused && fabsf(ma_avg) < 30 ? rest + 1 : 0;
	if (rest < REST_READINGS) {
		return;
	}
	rest = REST_READINGS;
	float off = s_mah / CAPACITY_MAH * 100 - percent_from_volts(v_avg);
	if (fabsf(off) > REST_TOLERANCE) {
		s_mah -= (off - copysignf(REST_TOLERANCE, off)) / 100.0f * CAPACITY_MAH * 0.02f;
	}
}

/* ---------- what uses the battery: average draw per condition ---------- */

static batt_load_t s_loads[BATT_LOADS];
static int s_n_loads;
static volatile int s_brightness = -1;

void battery_set_brightness(int percent)
{
	s_brightness = percent;
}

static void load_note(float discharge_ma)
{
	static int key_bright = -2;
	static bool key_cam;
	static int stable;
	int bright = s_brightness;
	bool cam = camera_live();
	if (bright != key_bright || cam != key_cam) {
		key_bright = bright;
		key_cam = cam;
		stable = 0;
		return;
	}
	if (bright < 0 || ++stable < 15) {
		return; /* 30 s to settle after a change */
	}
	portENTER_CRITICAL(&s_lock);
	batt_load_t *l = NULL;
	for (int i = 0; i < s_n_loads; i++) {
		if (s_loads[i].brightness == bright && s_loads[i].camera == cam) {
			l = &s_loads[i];
		}
	}
	if (!l && s_n_loads < BATT_LOADS) {
		l = &s_loads[s_n_loads++];
		*l = (batt_load_t){.brightness = bright, .camera = cam};
	}
	if (l) {
		int n = l->samples < 300 ? l->samples : 300; /* plain average, then a 10-minute moving one */
		l->ma = (l->ma * n + discharge_ma) / (n + 1);
		l->samples++;
	}
	portEXIT_CRITICAL(&s_lock);
}

int battery_loads(batt_load_t *out)
{
	portENTER_CRITICAL(&s_lock);
	int n = s_n_loads;
	for (int i = 0; i < n; i++) {
		out[i] = s_loads[i];
	}
	portEXIT_CRITICAL(&s_lock);
	return n;
}

float battery_hours_at(float ma)
{
	return ma > 1 ? CAPACITY_MAH * (100 - RESERVE_PCT) / 100.0f / ma : 0;
}

static void battery_task(void *arg)
{
	float ma_avg = 0, v_avg = 0, ma_long = 0;
	bool first = true;
	int log_every = 0, full_for = 0;
	int64_t last_us = 0;
	while (true) {
		int16_t raw_v, raw_shunt;
		if (ina_read(0x02, &raw_v) == ESP_OK && ina_read(0x01, &raw_shunt) == ESP_OK) {
			float volts = (uint16_t)raw_v * 0.00125f;
			float ma = raw_shunt * 0.0000025f / SHUNT_OHMS * 1000.0f * CHARGE_SIGN;
			/* Start counting at the first reading that shows a pack, not only at boot: an empty pack (or none)
			 * reads low then, and used to stay "No battery" until a restart even after charging */
			bool start = s_mah < 0 && volts >= 5.0f;
			if (start) {
				first = true; /* averages start over too, without the readings from before the pack */
			}
			/* smooth over about a minute (one reading every 2 s) */
			v_avg = first ? volts : v_avg * 0.9f + volts * 0.1f;
			ma_avg = first ? ma : ma_avg * 0.97f + ma * 0.03f;
			ma_long = first ? -ma : ma_long * 0.995f + -ma * 0.005f; /* ~7 min, for the time left */
			int64_t now_us = esp_timer_get_time();
			if (start) {
				soc_start(volts, ma);
			} else if (s_mah >= 0) {
				float hours = (now_us - last_us) / 3.6e9f;
				s_mah += ma * hours * (ma > 0 ? CHARGE_EFFICIENCY : 1.0f);
				s_mah = fminf(fmaxf(s_mah, 0), CAPACITY_MAH);
			}
			last_us = now_us;
			first = false;
			uint8_t in = 0;
			exp_read(EXP_IN_STA, &in);
			unsigned stat = (in & P_CHG_STAT) ? 1 : 0;

			batt_info_t b = {.volts = v_avg, .ma = ma_avg, .percent = -1, .minutes = -1, .mah_left = -1, .ma_long = ma_long};
			if (v_avg < 5.0f || s_mah < 0) {
				b.state = BATT_NONE;
			} else {
				/* Full: on power, (almost) no charge current, voltage at the top, for a minute */
				full_for = (!s_paused && ma_avg > -30 && fabsf(ma_avg) < 40 && v_avg > 8.2f) ? full_for + 1 : 0;
				if (full_for >= 30) {
					s_mah = CAPACITY_MAH;
				}
				/* Near empty the voltage is a good guide: pull the count down if it is too optimistic */
				int from_volts = percent_from_volts(v_avg - ma_avg / 1000.0f * PACK_OHMS);
				float pct_count = s_mah / CAPACITY_MAH * 100;
				if (ma_avg < -30 && from_volts < 15 && pct_count > from_volts + 3) {
					s_mah -= (pct_count - from_volts) / 100.0f * CAPACITY_MAH * 0.02f;
				}
				rest_correct(ma_avg, v_avg);
				soc_save();
				b.mah_left = s_mah;
				b.percent = (int)(s_mah / CAPACITY_MAH * 100 + 0.5f);
				if (ma_avg > 30) {
					b.state = BATT_CHARGING;
					float target = b.percent < s_limit ? CAPACITY_MAH * s_limit / 100.0f : CAPACITY_MAH;
					b.minutes = (int)(fmaxf(0, target - s_mah) / (ma_avg * CHARGE_EFFICIENCY) * 60);
				} else if (ma_avg < -30) {
					b.state = BATT_DISCHARGING;
					float usable = fmaxf(0, s_mah - RESERVE_PCT / 100.0f * CAPACITY_MAH);
					b.minutes = ma_long > 5 ? (int)(usable / ma_long * 60) : -1;
					load_note(-ma);
				} else {
					b.state = BATT_FULL;
				}
			}
			charge_control(b.percent);
			b.limit = s_limit;
			b.paused = s_paused;
			portENTER_CRITICAL(&s_lock);
			s_info = b;
			portEXIT_CRITICAL(&s_lock);
			/* Low battery: one event on the way down below 20%, armed again above 30% or on power */
			static bool warned;
			if (b.state == BATT_DISCHARGING && b.percent >= 0 && b.percent < 20 && !warned) {
				warned = true;
				events_add("battery_low", "Battery low: %d%%, about %d min left", b.percent, b.minutes);
			} else if (warned && (b.state == BATT_CHARGING || b.state == BATT_FULL || b.percent > 30)) {
				warned = false;
			}
			if (log_every-- <= 0) {
				log_every = 150; /* every 5 minutes */
				ESP_LOGI(TAG, "%.2f V (avg %.2f), %.0f mA (avg %.0f, 7 min %.0f), charger pin %u%s, %d%% (%.0f mAh), voltage says %d%%",
				         volts, v_avg, ma, ma_avg, -ma_long, (unsigned)stat, s_paused ? " (paused)" : "",
				         b.percent, s_mah,
				         percent_from_volts(v_avg - ma_avg / 1000.0f * PACK_OHMS));
			}
		}
		vTaskDelay(pdMS_TO_TICKS(2000));
	}
}

void battery_start(void)
{
	const i2c_device_config_t exp = {
		.dev_addr_length = I2C_ADDR_BIT_LEN_7,
		.device_address = EXP_ADDR,
		.scl_speed_hz = 400000,
	};
	s_exp_lock = xSemaphoreCreateMutex();
	esp_err_t err = i2c_master_bus_add_device(bsp_i2c_get_handle(), &exp, &s_exp);
	if (err == ESP_OK) {
		/* outputs: Wi-Fi power on, charging on, quick charge on (active low) */
		err |= exp_update(EXP_OUT_SET, P_WIFI | P_CHG_EN, P_QC_EN_N);
		err |= exp_update(EXP_OUT_H_IM, 0, P_WIFI | P_CHG_EN | P_QC_EN_N);
		err |= exp_update(EXP_IO_DIR, P_WIFI | P_CHG_EN | P_QC_EN_N, P_CHG_STAT);
		/* charger status is open drain: pull it up */
		err |= exp_update(EXP_PULL_SEL, P_CHG_STAT, 0);
		err |= exp_update(EXP_PULL_EN, P_CHG_STAT, 0);
	}
	if (err == ESP_OK) {
		vTaskDelay(pdMS_TO_TICKS(200)); /* let the C6 power up before esp_hosted talks to it */
		ESP_LOGI(TAG, "charging enabled, Wi-Fi power on");
	} else {
		ESP_LOGW(TAG, "IO expander 0x44: %s", esp_err_to_name(err));
	}

	const i2c_device_config_t dev = {
		.dev_addr_length = I2C_ADDR_BIT_LEN_7,
		.device_address = INA226_ADDR,
		.scl_speed_hz = 400000,
	};
	if (i2c_master_bus_add_device(bsp_i2c_get_handle(), &dev, &s_ina) != ESP_OK) {
		ESP_LOGW(TAG, "INA226 not added");
		return;
	}
	/* 16 averages, 1.1 ms bus and shunt conversions, continuous (as the factory firmware) */
	if (ina_write(0x00, 0x0527) != ESP_OK) {
		ESP_LOGW(TAG, "INA226 not answering at 0x%02x", INA226_ADDR);
		return;
	}
	xTaskCreate(battery_task, "battery", 3072, NULL, 3, NULL);
}

esp_err_t battery_usb_power(bool on)
{
	if (!s_exp) {
		return ESP_ERR_INVALID_STATE;
	}
	esp_err_t err = exp_update(EXP_OUT_SET, on ? P_USB_5V : 0, on ? 0 : P_USB_5V);
	if (err == ESP_OK) {
		err = exp_update(EXP_OUT_H_IM, 0, P_USB_5V);
	}
	if (err == ESP_OK) {
		err = exp_update(EXP_IO_DIR, P_USB_5V, 0);
	}
	if (err != ESP_OK) {
		ESP_LOGW(TAG, "USB-A power %s: %s", on ? "on" : "off", esp_err_to_name(err));
	}
	return err;
}

batt_info_t battery_info(void)
{
	portENTER_CRITICAL(&s_lock);
	batt_info_t b = s_info;
	portEXIT_CRITICAL(&s_lock);
	return b;
}

static void duration(int minutes, char *out, size_t size)
{
	if (minutes >= 60) {
		snprintf(out, size, "%d h %d min", minutes / 60, minutes % 60);
	} else {
		snprintf(out, size, "%d min", minutes);
	}
}

void battery_text(const batt_info_t *b, char *out, size_t size)
{
	char d[32] = "";
	if (b->minutes >= 0) {
		duration(b->minutes, d, sizeof d);
	}
	switch (b->state) {
	case BATT_NONE: snprintf(out, size, "No battery"); break;
	case BATT_DISCHARGING:
		snprintf(out, size, b->minutes >= 0 ? "%d%% · %s" : "%d%%", b->percent, d);
		break;
	case BATT_CHARGING:
		if (b->percent >= 97) {
			snprintf(out, size, "Charging %d%% · almost full", b->percent);
		} else if (b->minutes >= 0 && b->percent < b->limit && b->limit < 100) {
			snprintf(out, size, "Charging %d%% · %d%% in %s", b->percent, b->limit, d);
		} else {
			snprintf(out, size, b->minutes >= 0 ? "Charging %d%% · full in %s" : "Charging %d%%", b->percent, d);
		}
		break;
	case BATT_FULL: snprintf(out, size, "%d%% · on power", b->percent); break;
	default: snprintf(out, size, "Battery…");
	}
}
