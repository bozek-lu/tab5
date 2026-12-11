#pragma once

#include "esp_err.h"

typedef enum {
	WIFI_STATE_OFF,
	WIFI_STATE_NOT_SET_UP, /* secrets.h has no SSID */
	WIFI_STATE_CONNECTING,
	WIFI_STATE_CONNECTED,
	WIFI_STATE_FAILED,     /* the C6 did not start */
} wifi_state_t;

/** Start Wi-Fi (station) through the ESP32-C6 and sync the clock over NTP once connected. */
esp_err_t tab5_wifi_start(void);

wifi_state_t tab5_wifi_state(void);

/** Last disconnect reason (esp_wifi wifi_err_reason_t), 0 if none. */
int tab5_wifi_last_reason(void);

/** Call about once a second while not connected: starts the connection over when it hangs. */
void tab5_wifi_watch(void);
