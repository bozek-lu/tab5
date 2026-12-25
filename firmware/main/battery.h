/*
 * Battery (NP-F550, 2S Li-ion, 2000 mAh) through the INA226 power monitor at 0x41 on the system I2C
 * bus (5 mOhm shunt). Also turns charging on: the BSP leaves the charger's enable pin low.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

typedef enum {
	BATT_UNKNOWN,     /* monitor not found or no reading yet */
	BATT_NONE,        /* no battery in the slot */
	BATT_DISCHARGING,
	BATT_CHARGING,
	BATT_FULL,        /* on USB power, no charge current: full, or paused by the charge limit */
} batt_state_t;

typedef struct {
	batt_state_t state;
	float volts;      /* pack voltage */
	float ma;         /* smoothed current, positive = into the battery */
	int percent;      /* -1 when unknown */
	int minutes;      /* to empty when discharging, to full when charging; -1 when unknown */
	float mah_left;   /* counted charge left (coulomb counter), -1 when unknown */
	float ma_long;    /* discharge current averaged over ~7 minutes (positive), for the time left */
	int limit;        /* charge limit in %, 100 = none */
	bool paused;      /* charging switched off by the limit */
} batt_info_t;

/* Average draw measured for one condition (screen brightness, camera on or off) while on battery */
typedef struct {
	int brightness;   /* percent */
	bool camera;
	float ma;         /* average discharge current */
	int samples;      /* 2 s readings behind it */
} batt_load_t;

#define BATT_LOADS 6

void battery_start(void);
batt_info_t battery_info(void);
/* Short text such as "76% · 3 h 10 min" or "Charging 76% · full in 1 h 5 min" */
void battery_text(const batt_info_t *b, char *out, size_t size);
/* Stop charging at this percentage and start again BATT_LIMIT_BAND below it, to spare the pack; 100 = charge
 * to full. The Tab5 runs from USB meanwhile. */
#define BATT_LIMIT_BAND 5
void battery_set_limit(int percent);
/* The UI says what the screen brightness is, so draws can be told apart */
void battery_set_brightness(int percent);
/* Conditions measured so far (copied into out, at most BATT_LOADS); returns how many */
int battery_loads(batt_load_t *out);
/* Full-battery runtime at a given draw, in hours */
float battery_hours_at(float ma);
/* 5 V on the USB-A port (off until asked for); the same chip powers Wi-Fi, so only this file writes to it */
esp_err_t battery_usb_power(bool on);
