/* Data from homepi: the JSON files the Pi already writes for its Homepage dashboard. */
#pragma once

#include <stdbool.h>
#include <time.h>

#define HOMEPI_SONGS_SHOWN 3

typedef struct {
	bool have_status, have_glances, have_finance, have_lotto, have_receipts, have_devices, have_songs;
	time_t fetched; /* last time at least status.json came in */

	/* status.json */
	char containers[24], updated[12], uptime[48], temp[16], disk_free[24], power[24];
	bool containers_stopped;
	char sky[48], weather_temp[48], rain[40], rain_hours[40], wind[48], sun[40];
	char claude_plan[32], claude_5h_left[8], claude_5h_reset[32];
	char claude_week_left[8], claude_week_reset[32], claude_week_pace[40];
	int sent_today, reminders;

	/* Glances quicklook */
	float cpu, mem;

	/* finance.json */
	char fin_updated[24], balance[32], month_out[32], top_month[160], last_month_out[32];

	/* lotto.json, receipts.json, devices.json */
	char next_lotto[64], receipts_waiting[48];
	int devices_online;

	/* songs.json (piano songs on the Pi), newest first */
	int song_count;
	struct {
		char title[112];
		char meta[64];
	} songs[HOMEPI_SONGS_SHOWN];
} homepi_data_t;

/** Fetch everything. Fields of files that fail keep their previous values. */
void homepi_fetch(homepi_data_t *d);
