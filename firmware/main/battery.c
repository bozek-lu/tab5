#include "battery.h"
#include "events.h"

#include <math.h>
#include <stdio.h>

#include "bsp/m5stack_tab5.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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
#define P_QC_EN_N (1 << 5)
#define P_CHG_STAT (1 << 6)
#define P_CHG_EN (1 << 7)
/* Which sign of the shunt current means charging; set from a reading on hardware */
#define CHARGE_SIGN (-1.0f)

static i2c_master_dev_handle_t s_ina;
static i2c_master_dev_handle_t s_exp;
static batt_info_t s_info = {.state = BATT_UNKNOWN, .percent = -1, .minutes = -1};
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static esp_err_t exp_read(uint8_t reg, uint8_t *v)
{
	return i2c_master_transmit_receive(s_exp, &reg, 1, v, 1, 100);
}

/* Set the bits in `set` and clear those in `clear`, leaving the others alone */
static esp_err_t exp_update(uint8_t reg, uint8_t set, uint8_t clear)
{
	uint8_t v;
	esp_err_t err = exp_read(reg, &v);
	if (err == ESP_OK) {
		uint8_t b[2] = {reg, (uint8_t)((v | set) & ~clear)};
		err = i2c_master_transmit(s_exp, b, 2, 100);
	}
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

static void battery_task(void *arg)
{
	float ma_avg = 0, v_avg = 0;
	bool first = true;
	int log_every = 0;
	while (true) {
		int16_t raw_v, raw_shunt;
		if (ina_read(0x02, &raw_v) == ESP_OK && ina_read(0x01, &raw_shunt) == ESP_OK) {
			float volts = (uint16_t)raw_v * 0.00125f;
			float ma = raw_shunt * 0.0000025f / SHUNT_OHMS * 1000.0f * CHARGE_SIGN;
			/* smooth over about a minute (one reading every 2 s) */
			v_avg = first ? volts : v_avg * 0.9f + volts * 0.1f;
			ma_avg = first ? ma : ma_avg * 0.97f + ma * 0.03f;
			first = false;
			uint8_t in = 0;
			exp_read(EXP_IN_STA, &in);
			unsigned stat = (in & P_CHG_STAT) ? 1 : 0;

			batt_info_t b = {.volts = v_avg, .ma = ma_avg, .percent = -1, .minutes = -1};
			if (v_avg < 5.0f) {
				b.state = BATT_NONE;
			} else {
				b.percent = percent_from_volts(v_avg);
				if (ma_avg > 30) {
					b.state = BATT_CHARGING;
					b.minutes = (int)((100 - b.percent) / 100.0f * CAPACITY_MAH / ma_avg * 60);
				} else if (ma_avg < -30) {
					b.state = BATT_DISCHARGING;
					/* keep a 10% reserve: the pack shuts down at 6.0 V */
					float usable = fmaxf(0, b.percent - 10) / 100.0f * CAPACITY_MAH;
					b.minutes = (int)(usable / -ma_avg * 60);
				} else {
					b.state = BATT_FULL;
				}
			}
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
				ESP_LOGI(TAG, "%.2f V (avg %.2f), %.0f mA (avg %.0f), charger status pin %u, %d%%", volts, v_avg,
				         ma, ma_avg, (unsigned)stat, b.percent);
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
		} else {
			snprintf(out, size, b->minutes >= 0 ? "Charging %d%% · full in %s" : "Charging %d%%", b->percent, d);
		}
		break;
	case BATT_FULL: snprintf(out, size, "%d%% · on power", b->percent); break;
	default: snprintf(out, size, "Battery…");
	}
}
