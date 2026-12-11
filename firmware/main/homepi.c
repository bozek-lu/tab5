#include "homepi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "config.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "homepi";

/* GET a URL into a malloc'd, NUL-terminated buffer. NULL on any error or non-200 status. */
static char *http_get(const char *url)
{
	esp_http_client_config_t cfg = {.url = url, .timeout_ms = 5000};
	esp_http_client_handle_t h = esp_http_client_init(&cfg);
	if (!h) {
		return NULL;
	}
	char *buf = NULL;
	if (esp_http_client_open(h, 0) != ESP_OK) {
		ESP_LOGW(TAG, "%s: no connection", url);
		goto out;
	}
	esp_http_client_fetch_headers(h);
	int status = esp_http_client_get_status_code(h);
	if (status != 200) {
		ESP_LOGW(TAG, "%s: HTTP %d", url, status);
		goto out;
	}
	size_t cap = 4096, len = 0;
	buf = malloc(cap);
	while (buf) {
		if (cap - len < 1025) {
			char *bigger = realloc(buf, cap * 2);
			if (!bigger) {
				free(buf);
				buf = NULL;
				break;
			}
			buf = bigger;
			cap *= 2;
		}
		int n = esp_http_client_read(h, buf + len, cap - len - 1);
		if (n <= 0) {
			break;
		}
		len += n;
	}
	if (buf) {
		buf[len] = '\0';
	}
out:
	esp_http_client_close(h);
	esp_http_client_cleanup(h);
	return buf;
}

static cJSON *get_json(const char *url)
{
	char *body = http_get(url);
	if (!body) {
		return NULL;
	}
	cJSON *json = cJSON_Parse(body);
	free(body);
	if (!json) {
		ESP_LOGW(TAG, "%s: bad JSON", url);
	}
	return json;
}

/* Drop emoji and pictographs (the TrueType font has none) and trim spaces. */
static void strip_symbols(char *s)
{
	unsigned char *r = (unsigned char *)s, *w = (unsigned char *)s;
	while (*r) {
		if (*r >= 0xF0) { /* 4-byte UTF-8: emoji */
			r += 4;
		} else if (r[0] == 0xEF && r[1] == 0xB8 && r[2] == 0x8F) { /* U+FE0F variation selector */
			r += 3;
		} else if (r[0] == 0xE2 && r[1] >= 0x98 && r[1] <= 0x9E) { /* U+2600..U+27BF symbols */
			r += 3;
		} else {
			*w++ = *r++;
		}
	}
	*w = '\0';
	while (w > (unsigned char *)s && w[-1] == ' ') {
		*--w = '\0';
	}
	char *start = s;
	while (*start == ' ') {
		start++;
	}
	memmove(s, start, strlen(start) + 1);
}

static void str(const cJSON *obj, const char *key, char *out, size_t size)
{
	const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
	if (cJSON_IsString(item)) {
		strlcpy(out, item->valuestring, size);
		strip_symbols(out);
	} else if (cJSON_IsNumber(item)) {
		snprintf(out, size, "%g", item->valuedouble);
	}
}

static int num(const cJSON *obj, const char *key, int fallback)
{
	const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
	return cJSON_IsNumber(item) ? item->valueint : fallback;
}

static void parse_status(homepi_data_t *d, const cJSON *j)
{
	str(j, "containers", d->containers, sizeof d->containers);
	const cJSON *stopped = cJSON_GetObjectItemCaseSensitive(j, "stopped");
	d->containers_stopped = cJSON_IsArray(stopped) && cJSON_GetArraySize(stopped) > 0;
	str(j, "updated", d->updated, sizeof d->updated);
	str(j, "uptime", d->uptime, sizeof d->uptime);
	str(j, "temp", d->temp, sizeof d->temp);
	str(j, "disk_free", d->disk_free, sizeof d->disk_free);
	str(j, "power", d->power, sizeof d->power);
	str(j, "weather_sky", d->sky, sizeof d->sky);
	str(j, "weather_temp", d->weather_temp, sizeof d->weather_temp);
	str(j, "weather_rain", d->rain, sizeof d->rain);
	str(j, "weather_rain_hours", d->rain_hours, sizeof d->rain_hours);
	str(j, "weather_wind", d->wind, sizeof d->wind);
	str(j, "weather_sun", d->sun, sizeof d->sun);
	str(j, "claude_plan", d->claude_plan, sizeof d->claude_plan);
	str(j, "claude_5h_left", d->claude_5h_left, sizeof d->claude_5h_left);
	str(j, "claude_5h_reset", d->claude_5h_reset, sizeof d->claude_5h_reset);
	str(j, "claude_week_left", d->claude_week_left, sizeof d->claude_week_left);
	str(j, "claude_week_reset", d->claude_week_reset, sizeof d->claude_week_reset);
	str(j, "claude_week_pace", d->claude_week_pace, sizeof d->claude_week_pace);
	d->sent_today = num(j, "sent_today", 0);
	d->reminders = num(j, "reminders", 0);
}

static int cmp_added_desc(const void *a, const void *b)
{
	const char *x = cJSON_GetStringValue(cJSON_GetObjectItem(*(cJSON *const *)a, "added"));
	const char *y = cJSON_GetStringValue(cJSON_GetObjectItem(*(cJSON *const *)b, "added"));
	return strcmp(y ? y : "", x ? x : "");
}

static void parse_songs(homepi_data_t *d, const cJSON *j)
{
	int n = cJSON_GetArraySize(j);
	d->song_count = n;
	memset(d->songs, 0, sizeof d->songs);
	if (n == 0) {
		return;
	}
	cJSON **items = malloc(n * sizeof *items);
	if (!items) {
		return;
	}
	int i = 0;
	const cJSON *it;
	cJSON_ArrayForEach(it, j) items[i++] = (cJSON *)it;
	qsort(items, n, sizeof *items, cmp_added_desc);

	for (i = 0; i < n && i < HOMEPI_SONGS_SHOWN; i++) {
		str(items[i], "title", d->songs[i].title, sizeof d->songs[i].title);
		char source[24] = "", added[24] = "";
		str(items[i], "source", source, sizeof source);
		str(items[i], "added", added, sizeof added); /* 2026-11-23T00:01:44 */
		int secs = num(items[i], "seconds", 0);
		char day[8] = "";
		if (strlen(added) >= 10) {
			snprintf(day, sizeof day, "%.2s.%.2s", added + 8, added + 5);
		}
		snprintf(d->songs[i].meta, sizeof d->songs[i].meta, "%s · %d:%02d · %s", day, secs / 60, secs % 60,
		         source);
	}
	free(items);
}

void homepi_fetch(homepi_data_t *d)
{
	cJSON *j;

	if ((j = get_json(HOMEPI_STATUS_URL "status.json"))) {
		parse_status(d, j);
		d->have_status = true;
		d->fetched = time(NULL);
		cJSON_Delete(j);
	}
	if ((j = get_json(HOMEPI_GLANCES))) {
		const cJSON *cpu = cJSON_GetObjectItem(j, "cpu"), *mem = cJSON_GetObjectItem(j, "mem");
		if (cJSON_IsNumber(cpu) && cJSON_IsNumber(mem)) {
			d->cpu = cpu->valuedouble;
			d->mem = mem->valuedouble;
			d->have_glances = true;
		}
		cJSON_Delete(j);
	}
	if ((j = get_json(HOMEPI_STATUS_URL "finance.json"))) {
		str(j, "updated", d->fin_updated, sizeof d->fin_updated);
		str(j, "balance", d->balance, sizeof d->balance);
		str(j, "month_out", d->month_out, sizeof d->month_out);
		str(j, "top_month", d->top_month, sizeof d->top_month);
		str(j, "last_month_out", d->last_month_out, sizeof d->last_month_out);
		d->have_finance = true;
		cJSON_Delete(j);
	}
	if ((j = get_json(HOMEPI_STATUS_URL "lotto.json"))) {
		str(j, "next_lotto", d->next_lotto, sizeof d->next_lotto);
		d->have_lotto = true;
		cJSON_Delete(j);
	}
	if ((j = get_json(HOMEPI_STATUS_URL "receipts.json"))) {
		str(j, "waiting", d->receipts_waiting, sizeof d->receipts_waiting);
		d->have_receipts = true;
		cJSON_Delete(j);
	}
	if ((j = get_json(HOMEPI_STATUS_URL "devices.json"))) {
		d->devices_online = num(j, "count", 0);
		d->have_devices = true;
		cJSON_Delete(j);
	}
	if ((j = get_json(HOMEPI_SONGS))) {
		if (cJSON_IsArray(j)) {
			parse_songs(d, j);
			d->have_songs = true;
		}
		cJSON_Delete(j);
	}
}
