/*
 * Battery (NP-F550, 2S Li-ion, 2000 mAh) through the INA226 power monitor at 0x41 on the system I2C
 * bus (5 mOhm shunt). Also turns charging on: the BSP leaves the charger's enable pin low.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
	BATT_UNKNOWN,     /* monitor not found or no reading yet */
	BATT_NONE,        /* no battery in the slot */
	BATT_DISCHARGING,
	BATT_CHARGING,
	BATT_FULL,        /* on USB power, battery full (no charge current) */
} batt_state_t;

typedef struct {
	batt_state_t state;
	float volts;      /* pack voltage */
	float ma;         /* smoothed current, positive = into the battery */
	int percent;      /* -1 when unknown */
	int minutes;      /* to empty when discharging, to full when charging; -1 when unknown */
} batt_info_t;

void battery_start(void);
batt_info_t battery_info(void);
/* Short text such as "76% · 3 h 10 min" or "Charging 76% · full in 1 h 5 min" */
void battery_text(const batt_info_t *b, char *out, size_t size);
