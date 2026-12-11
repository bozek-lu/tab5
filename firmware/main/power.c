/*
 * Power saving.
 *
 * Processor: the MIPI-DSI display driver holds a "CPU at max" lock for as long as the screen is on,
 * so automatic frequency scaling never lowers the clock. Instead the maximum itself is set to 180 MHz
 * (half of 360). Only the cores slow down: at 180 MHz the P4 keeps memory, system and APB clocks the
 * same as at 360 (see rtc_clk_cpu_freq_to_cpll_mhz), so the display, PSRAM and SDIO are unaffected.
 * The cores already sleep (WFI) when idle; this lowers what they burn while drawing.
 * While the camera is in use the maximum goes back to 360 MHz (ISP, PPA turning, JPEG).
 *
 * Wi-Fi (on the C6): maximum modem power save, waking every third beacon (about 300 ms), so a request
 * to the Tab5 can wait that long to be answered; none while the camera streams or someone is talking.
 */
#include "power.h"

#include "esp_log.h"
#include "esp_pm.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "power";

#define SAVE_MHZ 180
#define FULL_MHZ 360

static bool s_camera, s_voice;
static SemaphoreHandle_t s_lock; /* camera and talk switch Wi-Fi from different tasks */
static bool s_wifi_ready;
static int s_mhz = FULL_MHZ;
static wifi_ps_type_t s_ps = WIFI_PS_NONE;

static void set_cpu(int mhz)
{
	esp_pm_config_t pm = {.max_freq_mhz = mhz, .min_freq_mhz = mhz, .light_sleep_enable = false};
	esp_err_t err = esp_pm_configure(&pm);
	if (err == ESP_OK) {
		s_mhz = mhz;
	} else {
		ESP_LOGW(TAG, "processor at %d MHz: %s", mhz, esp_err_to_name(err));
	}
}

static void set_wifi(void)
{
	if (!s_wifi_ready) {
		return;
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	wifi_ps_type_t want = s_camera || s_voice ? WIFI_PS_NONE : WIFI_PS_MAX_MODEM;
	esp_err_t err = esp_wifi_set_ps(want);
	if (err == ESP_OK) {
		s_ps = want;
	} else {
		ESP_LOGW(TAG, "Wi-Fi power save: %s", esp_err_to_name(err));
	}
	xSemaphoreGive(s_lock);
}

void power_init(void)
{
	s_lock = xSemaphoreCreateMutex();
	set_cpu(SAVE_MHZ);
	ESP_LOGI(TAG, "processor at %d MHz", s_mhz);
}

void power_wifi_ready(void)
{
	wifi_ps_type_t was = WIFI_PS_NONE;
	esp_wifi_get_ps(&was);
	s_wifi_ready = true;
	set_wifi();
	ESP_LOGI(TAG, "Wi-Fi power save %d -> %d", (int)was, (int)s_ps);
}

void power_camera(bool live)
{
	s_camera = live;
	set_cpu(live ? FULL_MHZ : SAVE_MHZ);
	set_wifi();
	ESP_LOGI(TAG, "%s: processor %d MHz, Wi-Fi power save %s", live ? "camera on" : "camera off", s_mhz,
	         power_wifi_ps());
}

void power_voice(bool active)
{
	s_voice = active;
	set_wifi();
}

int power_cpu_mhz(void)
{
	return s_mhz;
}

const char *power_wifi_ps(void)
{
	return s_ps == WIFI_PS_MAX_MODEM ? "max" : s_ps == WIFI_PS_MIN_MODEM ? "min" : "off";
}
