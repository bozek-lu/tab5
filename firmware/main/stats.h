#pragma once
/*
 * The Tab5's own numbers for the Term view and its details: processor load and temperature, memory, Wi-Fi,
 * plus history for the small bar graphs (the Pi's processor load and the home's internet traffic too, fed by ui.c).
 * A low-priority task samples every 10 s; readers get copies.
 */
#include <stdint.h>

typedef enum { HIST_PI_CPU, HIST_TAB5_CPU, HIST_TAB5_BATT, HIST_INTERNET, HIST_COUNT } hist_t;

/* HIST_SLOTS averages per series. The Term graphs (internet download, Tab5 processor) use 1-minute slots, the last
 * 36 minutes, so they move; the details panels' graphs (Pi processor, Tab5 battery) 10-minute slots, 6 hours. */
#define HIST_SLOTS 36
int hist_slot_seconds(hist_t h);

typedef struct {
	int cpu;             /* percent busy, both cores; -1 until two samples exist */
	float chip_c;        /* processor temperature; < -100 when unknown */
	int mhz;             /* processor clock now (360 lit, 180 dark) */
	unsigned ram_free;   /* internal RAM, the scarce kind */
	unsigned ram_largest;
	unsigned psram_free;
	int rssi;            /* dBm, 0 when not connected */
	int64_t uptime_s;
} tab5_stats_t;

void stats_start(void);
tab5_stats_t stats_tab5(void);
/* From ui.c after each refresh from homepi */
void stats_pi(float cpu);
void stats_internet(float down_bytes_per_s);
/* Oldest first, HIST_SLOTS values, the last one the slot still filling; < 0 where nothing was recorded */
void stats_history(hist_t h, float out[HIST_SLOTS]);
