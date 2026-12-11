#include "events.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "bsp/m5stack_tab5.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdcard.h"

static const char *TAG = "events";

#define DIR       BSP_SD_MOUNT_POINT "/tab5"
#define FILE_PATH DIR "/events.jsonl"
#define OLD_PATH  DIR "/events.old"
#define MAX_FILE  (256 * 1024)

typedef struct {
	uint32_t seq;
	int64_t time;   /* Unix time, 0 when the clock was not set yet */
	uint32_t uptime; /* seconds since boot */
	bool on_sd;
	char type[20];
	char text[120];
} event_t;

static event_t *s_ring; /* EVENTS_KEEP entries, oldest first once full */
static int s_count;
static uint32_t s_seq;
static bool s_seq_loaded, s_sd;
static SemaphoreHandle_t s_lock;

static void lock(void)
{
	if (!s_lock) {
		s_lock = xSemaphoreCreateMutex(); /* first use is in app_main, before other tasks add events */
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
	xSemaphoreGive(s_lock);
}

static bool ring_ready(void)
{
	if (!s_ring) {
		s_ring = heap_caps_calloc(EVENTS_KEEP, sizeof(event_t), MALLOC_CAP_SPIRAM);
	}
	return s_ring != NULL;
}

static void ring_put(const event_t *e)
{
	if (s_count == EVENTS_KEEP) {
		memmove(&s_ring[0], &s_ring[1], (EVENTS_KEEP - 1) * sizeof(event_t));
		s_count--;
	}
	s_ring[s_count++] = *e;
}

static cJSON *to_json(const event_t *e)
{
	cJSON *j = cJSON_CreateObject();
	cJSON_AddNumberToObject(j, "seq", e->seq);
	cJSON_AddNumberToObject(j, "time", (double)e->time);
	cJSON_AddNumberToObject(j, "uptime", e->uptime);
	cJSON_AddStringToObject(j, "type", e->type);
	cJSON_AddStringToObject(j, "text", e->text);
	return j;
}

static void append_sd(event_t *e)
{
	struct stat st;
	if (stat(FILE_PATH, &st) == 0 && st.st_size > MAX_FILE) {
		remove(OLD_PATH);
		rename(FILE_PATH, OLD_PATH);
	}
	FILE *f = fopen(FILE_PATH, "a");
	if (!f) {
		return;
	}
	cJSON *j = to_json(e);
	char *line = cJSON_PrintUnformatted(j);
	cJSON_Delete(j);
	if (line) {
		fprintf(f, "%s\n", line);
		free(line);
		e->on_sd = true;
	}
	fclose(f);
}

void events_add(const char *type, const char *fmt, ...)
{
	event_t e = {0};
	strlcpy(e.type, type, sizeof e.type);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(e.text, sizeof e.text, fmt, ap);
	va_end(ap);
	time_t now = time(NULL);
	e.time = now > 1700000000 ? (int64_t)now : 0;
	e.uptime = (uint32_t)(esp_timer_get_time() / 1000000);

	lock();
	nvs_handle_t h;
	bool nvs = nvs_open("events", NVS_READWRITE, &h) == ESP_OK;
	if (!s_seq_loaded) {
		if (nvs) {
			nvs_get_u32(h, "seq", &s_seq);
		}
		s_seq_loaded = true;
	}
	e.seq = ++s_seq;
	if (nvs) {
		nvs_set_u32(h, "seq", s_seq);
		nvs_commit(h);
		nvs_close(h);
	}
	if (s_sd) {
		append_sd(&e);
	}
	if (ring_ready()) {
		ring_put(&e);
	}
	unlock();
	ESP_LOGI(TAG, "#%lu %s: %s", (unsigned long)e.seq, e.type, e.text);
}

void events_sd_ready(void)
{
	if (!sdcard_mounted()) {
		return;
	}
	mkdir(DIR, 0775);
	lock();
	s_sd = true;
	if (!ring_ready()) {
		unlock();
		return;
	}
	/* Events from before the mount (this boot) wait in the ring; older ones come back from the card */
	event_t *pending = heap_caps_malloc(EVENTS_KEEP * sizeof(event_t), MALLOC_CAP_SPIRAM); /* not the stack */
	int n_pending = 0;
	if (!pending) {
		unlock();
		return;
	}
	for (int i = 0; i < s_count; i++) {
		if (!s_ring[i].on_sd) {
			pending[n_pending++] = s_ring[i];
		}
	}
	s_count = 0;
	FILE *f = fopen(FILE_PATH, "r");
	if (f) {
		char line[400];
		while (fgets(line, sizeof line, f)) {
			cJSON *j = cJSON_Parse(line);
			if (!j) {
				continue;
			}
			event_t e = {.on_sd = true};
			e.seq = (uint32_t)cJSON_GetNumberValue(cJSON_GetObjectItem(j, "seq"));
			e.time = (int64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(j, "time"));
			e.uptime = (uint32_t)cJSON_GetNumberValue(cJSON_GetObjectItem(j, "uptime"));
			const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(j, "type"));
			const char *x = cJSON_GetStringValue(cJSON_GetObjectItem(j, "text"));
			strlcpy(e.type, t ? t : "", sizeof e.type);
			strlcpy(e.text, x ? x : "", sizeof e.text);
			cJSON_Delete(j);
			bool dup = false;
			for (int i = 0; i < n_pending; i++) {
				dup |= pending[i].seq == e.seq;
			}
			if (e.seq && !dup) {
				ring_put(&e);
			}
		}
		fclose(f);
	}
	for (int i = 0; i < n_pending; i++) {
		append_sd(&pending[i]);
		ring_put(&pending[i]);
	}
	free(pending);
	unlock();
	ESP_LOGI(TAG, "on the SD card: %s (%d in memory)", FILE_PATH, s_count);
}

char *events_json(uint32_t after)
{
	cJSON *root = cJSON_CreateObject();
	cJSON *arr = cJSON_AddArrayToObject(root, "events");
	lock();
	cJSON_AddNumberToObject(root, "last", s_seq);
	for (int i = 0; s_ring && i < s_count; i++) {
		if (s_ring[i].seq > after) {
			cJSON_AddItemToArray(arr, to_json(&s_ring[i]));
		}
	}
	unlock();
	char *out = cJSON_PrintUnformatted(root);
	cJSON_Delete(root);
	return out;
}

uint32_t events_last(void)
{
	lock();
	if (!s_seq_loaded) {
		nvs_handle_t h;
		if (nvs_open("events", NVS_READONLY, &h) == ESP_OK) {
			nvs_get_u32(h, "seq", &s_seq);
			nvs_close(h);
		}
		s_seq_loaded = true;
	}
	uint32_t v = s_seq;
	unlock();
	return v;
}
