/*
 * Copy this file to secrets.h (git-ignored) and fill in your Wi-Fi.
 * The Tab5's Wi-Fi chip (ESP32-C6) supports 2.4 GHz and 5 GHz Wi-Fi 6.
 */
#pragma once

#define WIFI_SSID     ""
#define WIFI_PASSWORD ""

/*
 * Network for the "Guest Wi-Fi" code. Best the router's separate guest network: people on the home one can also open
 * homepi's dashboard. Empty = the code shares the network above.
 */
#define GUEST_SSID     ""
#define GUEST_PASSWORD ""

/*
 * Password for updates over Wi-Fi (POST /ota with header X-Token). Leave empty to turn OTA off.
 * Any long random string, e.g. python -c "import secrets; print(secrets.token_urlsafe(24))"
 */
#define OTA_TOKEN     ""

/* homepi's address on your LAN (use its IP: the Tab5 trusts its proxy by address). Empty = homepi.local */
#define HOMEPI_HOST    ""

/* Forecast location, e.g. "52.23" and "21.01" (two decimals is city level). Empty = no forecast */
#define HOME_LATITUDE  ""
#define HOME_LONGITUDE ""
