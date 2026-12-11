/*
 * Copy this file to secrets.h (git-ignored) and fill in your Wi-Fi.
 * The Tab5's Wi-Fi chip (ESP32-C6) supports 2.4 GHz and 5 GHz Wi-Fi 6.
 */
#pragma once

#define WIFI_SSID     ""
#define WIFI_PASSWORD ""

/*
 * Password for updates over Wi-Fi (POST /ota with header X-Token). Leave empty to turn OTA off.
 * Any long random string, e.g. python -c "import secrets; print(secrets.token_urlsafe(24))"
 */
#define OTA_TOKEN     ""
