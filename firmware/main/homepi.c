#include "creds.h"
#include "homepi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "homepi";

const char *const HOMEPI_SRC_NAME[SRC_COUNT] = {
	"status.json", "Glances quicklook", "Glances containers", "finance.json", "lotto.json",
	"receipts.json", "devices.json", "songs.json", "diet.json", "Open-Meteo forecast", "notifications.json", "year.json", "reminders.json", "Pandora's messages", "Glances network",
};

/* Paths on homepi (its address is private: creds_homepi()); the forecast is built in url_for() */
static const char *const PATHS[SRC_COUNT] = {
	HOMEPI_STATUS_PATH "status.json",
	HOMEPI_GLANCES "quicklook",
	HOMEPI_GLANCES "containers",
	HOMEPI_STATUS_PATH "finance.json",
	HOMEPI_STATUS_PATH "lotto.json",
	HOMEPI_STATUS_PATH "receipts.json",
	HOMEPI_STATUS_PATH "devices.json",
	HOMEPI_SONGS,
	HOMEPI_STATUS_PATH "diet.json",
	NULL,
	HOMEPI_STATUS_PATH "notifications.json",
	HOMEPI_STATUS_PATH "year.json",
	HOMEPI_STATUS_PATH "reminders.json",
	HOMEPI_PANDORA "messages.json",
	HOMEPI_GLANCES "network",
};

/* false when the source cannot be fetched (no forecast location set up) */
static bool url_for(int i, char *out, size_t size)
{
	if (i == SRC_FORECAST) {
		if (!creds_latitude()[0] || !creds_longitude()[0]) {
			return false;
		}
		snprintf(out, size, FORECAST_URL, creds_latitude(), creds_longitude());
		return true;
	}
	snprintf(out, size, "http://%s%s", creds_homepi(), PATHS[i]);
	return true;
}

/* GET a URL into a malloc'd, NUL-terminated buffer. NULL on any error or non-200 status, or when the body
 * is shorter than announced. */
static char *http_get(const char *url, size_t *size)
{
	esp_http_client_config_t cfg = {.url = url, .timeout_ms = 6000, .buffer_size = 2048};
	if (strncmp(url, "https:", 6) == 0) {
		cfg.crt_bundle_attach = esp_crt_bundle_attach;
	}
	esp_http_client_handle_t h = esp_http_client_init(&cfg);
	if (!h) {
		return NULL;
	}
	char *buf = NULL;
	if (esp_http_client_open(h, 0) != ESP_OK) {
		ESP_LOGW(TAG, "%s: no connection", url);
		goto out;
	}
	int64_t expected = esp_http_client_fetch_headers(h);
	int status = esp_http_client_get_status_code(h);
	if (status != 200) {
		ESP_LOGW(TAG, "%s: HTTP %d", url, status);
		goto out;
	}
	size_t cap = 8192, len = 0;
	buf = malloc(cap);
	while (buf) {
		if (cap - len < 2049) {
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
	if (buf && expected > 0 && (int64_t)len < expected) {
		ESP_LOGW(TAG, "%s: cut off after %u bytes", url, (unsigned)len);
		free(buf);
		buf = NULL;
	}
	if (buf) {
		buf[len] = '\0';
		if (size) {
			*size = len;
		}
	}
out:
	esp_http_client_close(h);
	esp_http_client_cleanup(h);
	return buf;
}

/* Drop emoji and pictographs (the fonts have none), then trim spaces. Works in place. */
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

static void clean_tree(cJSON *node)
{
	for (; node; node = node->next) {
		if (cJSON_IsString(node) && node->valuestring) {
			strip_symbols(node->valuestring);
		}
		clean_tree(node->child);
	}
}

void homepi_fetch(cJSON *fresh[SRC_COUNT], bool tried[SRC_COUNT])
{
	static time_t forecast_at;
	time_t now = time(NULL);
	bool gone = false; /* neither of the first two servers on homepi answers: do not wait 6 s for each of the rest */

	for (int i = 0; i < SRC_COUNT; i++) {
		fresh[i] = NULL;
		tried[i] = false;
		if (i == SRC_FORECAST && forecast_at && now - forecast_at < FORECAST_SECONDS) {
			continue;
		}
		char url[512];
		if (!url_for(i, url, sizeof url)) {
			continue;
		}
		tried[i] = true;
		if (gone && i != SRC_QUICK && i != SRC_FORECAST) {
			continue;
		}
		char *body = http_get(url, NULL);
		if (i == SRC_STATUS) {
			gone = !body;
		} else if (i == SRC_QUICK && body) {
			gone = false;
		}
		if (!body) {
			continue;
		}
		fresh[i] = cJSON_Parse(body);
		free(body);
		if (!fresh[i]) {
			ESP_LOGW(TAG, "%s: bad JSON", HOMEPI_SRC_NAME[i]);
			continue;
		}
		clean_tree(fresh[i]);
		if (i == SRC_FORECAST) {
			forecast_at = now;
		}
	}
}

void homepi_fetch_one(homepi_src_t src, cJSON *fresh[SRC_COUNT], bool tried[SRC_COUNT])
{
	char url[512];
	memset(fresh, 0, SRC_COUNT * sizeof *fresh);
	memset(tried, 0, SRC_COUNT * sizeof *tried);
	char *body = url_for(src, url, sizeof url) ? http_get(url, NULL) : NULL;
	if (!body) {
		return; /* not a failure worth showing: the next full round tries again */
	}
	fresh[src] = cJSON_Parse(body);
	free(body);
	if (fresh[src]) {
		tried[src] = true;
		clean_tree(fresh[src]);
	}
}

uint8_t *homepi_get(const char *path, size_t *size)
{
	char url[200];
	snprintf(url, sizeof url, "http://%s%s", creds_homepi(), path);
	return (uint8_t *)http_get(url, size);
}

cJSON *homepi_json(const char *path)
{
	char *body = (char *)homepi_get(path, NULL);
	cJSON *j = body ? cJSON_Parse(body) : NULL;
	free(body);
	clean_tree(j);
	return j;
}

uint8_t *homepi_song(const char *file, size_t *size)
{
	char url[640], *p = url;
	p += snprintf(url, 200, "http://%s" HOMEPI_SONGS_DIR, creds_homepi());
	for (const unsigned char *c = (const unsigned char *)file; *c && p < url + sizeof url - 4; c++) {
		bool plain = (*c >= '0' && *c <= '9') || ((*c | 32) >= 'a' && (*c | 32) <= 'z') || strchr("-_.~", *c);
		p += sprintf(p, plain ? "%c" : "%%%02X", *c);
	}
	return (uint8_t *)http_get(url, size);
}

void homepi_merge(homepi_docs_t *docs, cJSON *fresh[SRC_COUNT], const bool tried[SRC_COUNT])
{
	time_t now = time(NULL);
	for (int i = 0; i < SRC_COUNT; i++) {
		if (!tried[i]) {
			continue;
		}
		docs->failed[i] = fresh[i] == NULL;
		if (fresh[i]) {
			cJSON_Delete(docs->doc[i]);
			docs->doc[i] = fresh[i];
			docs->ok_at[i] = now;
			docs->saved[i] = false;
		}
	}
}

void homepi_restore(homepi_docs_t *docs, cJSON *saved[SRC_COUNT], const time_t at[SRC_COUNT])
{
	for (int i = 0; i < SRC_COUNT; i++) {
		if (!saved[i]) {
			continue;
		}
		if (docs->doc[i]) {
			cJSON_Delete(saved[i]);
		} else {
			docs->doc[i] = saved[i];
			docs->ok_at[i] = at[i];
			docs->saved[i] = true;
		}
		saved[i] = NULL;
	}
}

const char *jstr(const cJSON *obj, const char *key)
{
	static char num[8][24];
	static int slot;
	const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
	if (cJSON_IsString(item)) {
		return item->valuestring;
	}
	if (cJSON_IsNumber(item)) {
		char *s = num[slot++ % 8];
		snprintf(s, sizeof num[0], "%g", item->valuedouble);
		return s;
	}
	if (cJSON_IsBool(item)) {
		return cJSON_IsTrue(item) ? "yes" : "no";
	}
	return "";
}

double jnum(const cJSON *obj, const char *key, double fallback)
{
	const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
	if (cJSON_IsNumber(item)) {
		return item->valuedouble;
	}
	if (cJSON_IsString(item)) {
		char *end;
		double v = strtod(item->valuestring, &end);
		if (end != item->valuestring) {
			return v;
		}
	}
	return fallback;
}
