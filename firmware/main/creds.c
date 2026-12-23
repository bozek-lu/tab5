#include "creds.h"

#include <string.h>

#include "config.h"
#include "esp_log.h"
#include "nvs.h"

/* newer than some secrets.h files */
#ifndef GUEST_SSID
#define GUEST_SSID ""
#endif
#ifndef GUEST_PASSWORD
#define GUEST_PASSWORD ""
#endif

static const char *TAG = "creds";

enum { C_SSID, C_PASS, C_TOKEN, C_HOMEPI, C_LAT, C_LON, C_GUEST, C_GPASS, C_COUNT };

static const struct {
	const char *key;
	const char *compiled; /* from secrets.h, "" when not set there */
	const char *fallback; /* when neither secrets.h nor NVS has it */
} ITEMS[C_COUNT] = {
	[C_SSID] = {"ssid", WIFI_SSID, ""},
	[C_PASS] = {"pass", WIFI_PASSWORD, ""},
	[C_TOKEN] = {"token", OTA_TOKEN, ""},
	[C_HOMEPI] = {"homepi", HOMEPI_HOST, "homepi.local"},
	[C_LAT] = {"lat", HOME_LATITUDE, ""},
	[C_LON] = {"lon", HOME_LONGITUDE, ""},
	[C_GUEST] = {"guest", GUEST_SSID, ""},
	[C_GPASS] = {"gpass", GUEST_PASSWORD, ""},
};

static char s_val[C_COUNT][80];
static bool s_loaded;

static void load(void)
{
	if (s_loaded) {
		return;
	}
	s_loaded = true;
	nvs_handle_t h;
	bool nvs = nvs_open("creds", NVS_READWRITE, &h) == ESP_OK;
	bool changed = false;
	for (int i = 0; i < C_COUNT; i++) {
		char stored[80] = "";
		size_t len = sizeof stored;
		if (nvs && nvs_get_str(h, ITEMS[i].key, stored, &len) != ESP_OK) {
			stored[0] = 0;
		}
		if (ITEMS[i].compiled[0]) {
			/* set in secrets.h: it wins, and NVS keeps a copy for builds without it */
			strlcpy(s_val[i], ITEMS[i].compiled, sizeof s_val[i]);
			if (nvs && strcmp(stored, ITEMS[i].compiled) != 0) {
				nvs_set_str(h, ITEMS[i].key, ITEMS[i].compiled);
				changed = true;
			}
		} else {
			strlcpy(s_val[i], stored[0] ? stored : ITEMS[i].fallback, sizeof s_val[i]);
		}
	}
	if (nvs) {
		if (changed) {
			nvs_commit(h);
		}
		nvs_close(h);
	}
	ESP_LOGI(TAG, "Wi-Fi %s, homepi %s, forecast %s", s_val[C_SSID][0] ? "set up" : "not set up",
	         s_val[C_HOMEPI], s_val[C_LAT][0] ? "on" : "off (no location)");
}

#define GETTER(name, idx)                                                                                     \
	const char *name(void)                                                                                    \
	{                                                                                                          \
		load();                                                                                                \
		return s_val[idx];                                                                                     \
	}

GETTER(creds_ssid, C_SSID)
GETTER(creds_password, C_PASS)
GETTER(creds_guest_ssid, C_GUEST)
GETTER(creds_guest_password, C_GPASS)
GETTER(creds_ota_token, C_TOKEN)
GETTER(creds_homepi, C_HOMEPI)
GETTER(creds_latitude, C_LAT)
GETTER(creds_longitude, C_LON)
