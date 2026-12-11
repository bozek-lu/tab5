#include "creds.h"

#include <string.h>

#include "config.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "creds";

static char s_ssid[33], s_pass[65], s_token[80];
static bool s_loaded;

static void get(nvs_handle_t h, const char *key, char *out, size_t size)
{
	size_t len = size;
	if (nvs_get_str(h, key, out, &len) != ESP_OK) {
		out[0] = 0;
	}
}

/* Store a compiled-in value when it differs from what NVS holds */
static void keep(nvs_handle_t h, const char *key, const char *value, char *out, size_t size)
{
	char old[80];
	get(h, key, old, sizeof old);
	if (strcmp(old, value) != 0) {
		nvs_set_str(h, key, value);
	}
	strlcpy(out, value, size);
}

static void load(void)
{
	if (s_loaded) {
		return;
	}
	s_loaded = true;
	nvs_handle_t h;
	if (nvs_open("creds", NVS_READWRITE, &h) != ESP_OK) {
		strlcpy(s_ssid, WIFI_SSID, sizeof s_ssid);
		strlcpy(s_pass, WIFI_PASSWORD, sizeof s_pass);
		strlcpy(s_token, OTA_TOKEN, sizeof s_token);
		return;
	}
	if (strlen(WIFI_SSID) > 0) {
		/* built with secrets.h: it wins, and NVS keeps a copy for builds without it */
		keep(h, "ssid", WIFI_SSID, s_ssid, sizeof s_ssid);
		keep(h, "pass", WIFI_PASSWORD, s_pass, sizeof s_pass);
		keep(h, "token", OTA_TOKEN, s_token, sizeof s_token);
		nvs_commit(h);
	} else {
		get(h, "ssid", s_ssid, sizeof s_ssid);
		get(h, "pass", s_pass, sizeof s_pass);
		get(h, "token", s_token, sizeof s_token);
		ESP_LOGI(TAG, "no secrets.h in this build: Wi-Fi %s from NVS", s_ssid[0] ? "set up" : "not set up");
	}
	nvs_close(h);
}

const char *creds_ssid(void)
{
	load();
	return s_ssid;
}

const char *creds_password(void)
{
	load();
	return s_pass;
}

const char *creds_ota_token(void)
{
	load();
	return s_token;
}
