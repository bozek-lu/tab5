/* Settings that are not secret. Wi-Fi credentials live in secrets.h. */
#pragma once

/* TAB5_HAVE_SECRETS comes from main/CMakeLists.txt (not __has_include, which ccache misses) */
#ifdef TAB5_HAVE_SECRETS
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

/* homepi's address and the forecast location are private: secrets.h, kept in NVS (creds.c) */
#ifndef HOMEPI_HOST
#define HOMEPI_HOST ""
#endif
#ifndef HOME_LATITUDE
#define HOME_LATITUDE ""
#endif
#ifndef HOME_LONGITUDE
#define HOME_LONGITUDE ""
#endif
/* On homepi (host from creds_homepi()) */
#define HOMEPI_STATUS_PATH "/status/"            /* Homepage public/ JSON files */
#define HOMEPI_GLANCES     ":61208/api/4/"       /* + quicklook, containers, network */
#define HOMEPI_SONGS_DIR   ":8095/"              /* MIDI files for piano practice */
#define HOMEPI_SONGS       HOMEPI_SONGS_DIR "songs.json"
#define HOMEPI_PANDORA     ":8100/"              /* what Pandora sends (pandora.c); only the Tab5 may ask */
#define HOMEPI_TALK_PORT   8099                  /* walkie-talkie relay (talk.c) */

#define REFRESH_SECONDS   30
#define OFFLINE_SAVE_SECONDS 600 /* the copy of the data on the SD card (offline.c) */
#define OFFLINE_MOUNT_SECONDS 20 /* no Wi-Fi by then: show what the card has */

/* Hourly/daily forecast straight from Open-Meteo for HOME_LATITUDE/HOME_LONGITUDE (secrets.h); a printf format */
#define FORECAST_URL "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s" \
	"&timezone=Europe%%2FWarsaw&forecast_days=3" \
	"&hourly=temperature_2m,precipitation_probability,precipitation,weather_code,wind_speed_10m" \
	"&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_sum," \
	"precipitation_probability_max,wind_speed_10m_max,sunrise,sunset"
#define FORECAST_SECONDS  1800

/* Poland: CET/CEST */
/* Name on the LAN: http://tab5.local (mDNS) and the DHCP host name */
/* Camera: the screen rotation at which the (flipped) sensor picture is upright; for other rotations
 * frames are turned by the difference (counter-clockwise, like LVGL turns the dashboard) */
#define CAMERA_UPRIGHT_ROT 270

/* Official builds: GitHub Actions publishes every push to main as this release asset; POST /update
 * installs it (homepi does at night when it is newer) */
#define FIRMWARE_URL "https://github.com/bozek-lu/tab5/releases/download/firmware-latest/tab5.bin"

#define TAB5_HOSTNAME "tab5"

#define LOCAL_TZ          "CET-1CEST,M3.5.0,M10.5.0/3"

/* Updates over Wi-Fi need OTA_TOKEN in secrets.h; without it the update endpoint is off */
#ifndef OTA_TOKEN
#define OTA_TOKEN ""
#endif

/* Screen brightness by day and at night (percent) */
/* Brightness, night hours and screen off below are the defaults: Settings on the Tab5 changes them (kept in NVS) */
#define BRIGHTNESS_DAY    80
#define BRIGHTNESS_NIGHT  15
#define NIGHT_FROM_HOUR   23
#define NIGHT_TO_HOUR     7

/* On battery the backlight goes off after this long without a touch; a tap brings it back (ui.c).
 * The backlight takes about half of the battery: 189 mA at 80%, 98 mA with it off. */
#define SCREEN_OFF_SECONDS 600

/* Stop charging at this percentage, start again 5 below it; 100 = to full (battery.c). Also a Settings default. */
#define CHARGE_LIMIT 80

/*
 * Screen rotation for gravity along each accelerometer axis (orient.c). Native panel is portrait;
 * if the picture ends up upside down in some position, swap the pair for that axis.
 */
#define IMU_ROT_X_POS 90
#define IMU_ROT_X_NEG 270 /* lying in landscape reads x = -1 g; 90 showed upside down */
#define IMU_ROT_Y_POS 0
#define IMU_ROT_Y_NEG 180
/* Sign of the accelerometer's z axis when the Tab5 lies on its screen: leaning back on a stand reads z = -0.18 */
#define IMU_FACE_DOWN_Z 1
