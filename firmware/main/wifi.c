/*
 * Wi-Fi for the Tab5. The ESP32-P4 has no radio: esp_wifi_remote forwards the normal esp_wifi
 * API to the onboard ESP32-C6 over SDIO (esp_hosted), so the code below is plain ESP-IDF.
 */
#include "wifi.h"

#include "creds.h"
#include "power.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"

static const char *TAG = "wifi";

static volatile wifi_state_t s_state = WIFI_STATE_OFF;
static volatile int s_last_reason;
static bool s_sntp_started;
static bool s_mdns_started;
static volatile int64_t s_tried_at; /* last connection attempt */

static void try_connect(void)
{
	s_tried_at = esp_timer_get_time();
	esp_err_t err = esp_wifi_connect();
	if (err != ESP_OK) {
		ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err)); /* tab5_wifi_watch() tries again */
	}
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
		if (strlen(creds_ssid()) == 0) {
			/* No network set up yet: scan once to show the C6 radio works */
			s_state = WIFI_STATE_NOT_SET_UP;
			esp_wifi_scan_start(NULL, false);
			return;
		}
		s_state = WIFI_STATE_CONNECTING;
		try_connect();
	} else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
		uint16_t n = 0;
		esp_wifi_scan_get_ap_num(&n);
		esp_wifi_clear_ap_list();
		ESP_LOGI(TAG, "ESP32-C6 radio works: %u networks in range", n);
	} else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
		const wifi_event_sta_disconnected_t *d = data;
		s_last_reason = d->reason;
		if (s_state == WIFI_STATE_CONNECTED) {
			ESP_LOGW(TAG, "disconnected (reason %d), reconnecting", d->reason);
		} else {
			ESP_LOGW(TAG, "could not connect to \"%s\" (reason %d), retrying", creds_ssid(), d->reason);
		}
		s_state = WIFI_STATE_CONNECTING;
		try_connect();
	} else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
		const ip_event_got_ip_t *e = data;
		ESP_LOGI(TAG, "connected, IP " IPSTR, IP2STR(&e->ip_info.ip));
		s_last_reason = 0;
		s_state = WIFI_STATE_CONNECTED;
		if (!s_sntp_started) {
			esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
			esp_netif_sntp_init(&sntp);
			s_sntp_started = true;
		}
		if (!s_mdns_started && mdns_init() == ESP_OK) {
			mdns_hostname_set(TAB5_HOSTNAME);
			mdns_instance_name_set("Tab5 dashboard");
			mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
			s_mdns_started = true;
			ESP_LOGI(TAG, "reachable as http://%s.local", TAB5_HOSTNAME);
		}
	}
}

esp_err_t tab5_wifi_start(void)
{
	setenv("TZ", LOCAL_TZ, 1);
	tzset();

	ESP_ERROR_CHECK(esp_netif_init());
	esp_err_t err = esp_event_loop_create_default();
	if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
		return err;
	}
	esp_netif_t *sta = esp_netif_create_default_wifi_sta();
	esp_netif_set_hostname(sta, TAB5_HOSTNAME);

	wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
	err = esp_wifi_init(&init);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_wifi_init failed (%s): is the ESP32-C6 responding?", esp_err_to_name(err));
		s_state = WIFI_STATE_FAILED;
		return err;
	}

	ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
	ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

	wifi_config_t cfg = {0};
	strlcpy((char *)cfg.sta.ssid, creds_ssid(), sizeof cfg.sta.ssid);
	strlcpy((char *)cfg.sta.password, creds_password(), sizeof cfg.sta.password);
	cfg.sta.threshold.authmode = strlen(creds_password()) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
	cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
	cfg.sta.listen_interval = 3; /* with power save: wake for every third beacon */

	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
	err = esp_wifi_start();
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
		s_state = WIFI_STATE_FAILED;
		return err;
	}
	power_wifi_ready();
	if (strlen(creds_ssid()) == 0) {
		ESP_LOGW(TAG, "no Wi-Fi set up: copy main/secrets.example.h to main/secrets.h and fill it in");
	} else {
		ESP_LOGI(TAG, "connecting to \"%s\"", creds_ssid());
	}
	return ESP_OK;
}

/* The C6 normally answers every attempt with "connected" or "disconnected" within seconds. Once it did
 * neither after a restart, and nothing tried again. */
void tab5_wifi_watch(void)
{
	if (s_state == WIFI_STATE_CONNECTING && s_tried_at && esp_timer_get_time() - s_tried_at > 25LL * 1000000) {
		ESP_LOGW(TAG, "no answer for 25 s (last reason %d), connecting again", s_last_reason);
		esp_wifi_disconnect(); /* its "disconnected" event connects again; if none comes, do it here */
		vTaskDelay(pdMS_TO_TICKS(500));
		if (esp_timer_get_time() - s_tried_at > 2 * 1000000) {
			try_connect();
		}
	}
}

wifi_state_t tab5_wifi_state(void)
{
	return s_state;
}

int tab5_wifi_last_reason(void)
{
	return s_last_reason;
}
