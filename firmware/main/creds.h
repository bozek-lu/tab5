/*
 * Wi-Fi network and update key. A build with secrets.h stores them in NVS; a build without it (GitHub's,
 * installed through homepi) reads them back from NVS, so such an update keeps the Tab5 online.
 */
#pragma once

const char *creds_ssid(void);
const char *creds_password(void);
const char *creds_ota_token(void); /* "" = updates with a key (POST /ota) are off */
