/*
 * Settings that stay out of the public repo: Wi-Fi, update key, homepi's address and the forecast
 * location. A build with secrets.h stores them in NVS; a build without it (GitHub's, installed through
 * homepi) reads them back from NVS, so such an update keeps the Tab5 online and pointed at home.
 */
#pragma once

const char *creds_ssid(void);
const char *creds_password(void);
const char *creds_guest_ssid(void); /* the router's guest network for the guest Wi-Fi code, "" = share the home one */
const char *creds_guest_password(void);
const char *creds_ota_token(void); /* "" = updates with a key (POST /ota) are off */
const char *creds_homepi(void);    /* homepi's LAN address (an IP: also used to trust its proxy); default homepi.local */
const char *creds_latitude(void);  /* forecast location, "" = no forecast */
const char *creds_longitude(void);
