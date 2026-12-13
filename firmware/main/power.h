#pragma once
#include <stdbool.h>

/* Battery savers: processor at half speed while the backlight is off (a lit display needs full speed) and
 * Wi-Fi power save; both go back to full while the camera or talk is in use, so the stream stays smooth. */
void power_init(void);
/* After Wi-Fi has started: turn its power save on (or off while the camera is in use) */
void power_wifi_ready(void);
void power_camera(bool live);
/* The backlight is off: half speed. Call with false, and only then switch the light on. */
void power_screen_dark(bool dark);
/* Someone is talking through the walkie-talkie: no Wi-Fi power save (it adds up to 0.3 s of delay) */
void power_voice(bool active);
/* Current processor speed (MHz) and Wi-Fi power save, for the details panel and status.json */
int power_cpu_mhz(void);
const char *power_wifi_ps(void);
