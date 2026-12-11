/* Settings that are not secret. Wi-Fi credentials live in secrets.h. */
#pragma once

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

/* homepi on the LAN (an IP avoids needing mDNS on the Tab5) */
#define HOMEPI_HOST       "<homepi>"
#define HOMEPI_STATUS_URL "http://" HOMEPI_HOST "/status/"          /* Homepage public/ JSON files */
#define HOMEPI_GLANCES    "http://" HOMEPI_HOST ":61208/api/4/quicklook"
#define HOMEPI_SONGS      "http://" HOMEPI_HOST ":8095/songs.json"

#define REFRESH_SECONDS   30

/* Poland: CET/CEST */
#define LOCAL_TZ          "CET-1CEST,M3.5.0,M10.5.0/3"

/* Screen brightness by day and at night (percent) */
#define BRIGHTNESS_DAY    80
#define BRIGHTNESS_NIGHT  15
#define NIGHT_FROM_HOUR   23
#define NIGHT_TO_HOUR     7
