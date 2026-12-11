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
	"receipts.json", "devices.json", "songs.json", "diet.json", "Open-Meteo forecast", "notifications.json",
};

static const char *const URLS[SRC_COUNT] = {
	HOMEPI_STATUS_URL "status.json",
	HOMEPI_GLANCES "quicklook",
	HOMEPI_GLANCES "containers",
	HOMEPI_STATUS_URL "finance.json",
	HOMEPI_STATUS_URL "lotto.json",
	HOMEPI_STATUS_URL "receipts.json",
	HOMEPI_STATUS_URL "devices.json",
	HOMEPI_SONGS,
	HOMEPI_STATUS_URL "diet.json",
	FORECAST_URL,
	HOMEPI_STATUS_URL "notifications.json",
};

/* GET a URL into a malloc'd, NUL-terminated buffer. NULL on any error or non-200 status. */
static char *http_get(const char *url)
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
	esp_http_client_fetch_headers(h);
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
	if (buf) {
		buf[len] = '\0';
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

	for (int i = 0; i < SRC_COUNT; i++) {
		fresh[i] = NULL;
		tried[i] = false;
		if (i == SRC_FORECAST && forecast_at && now - forecast_at < FORECAST_SECONDS) {
			continue;
		}
		tried[i] = true;
		char *body = http_get(URLS[i]);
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
		}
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
