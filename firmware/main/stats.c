#include "stats.h"

#include <string.h>

#include "battery.h"
#include "driver/temperature_sensor.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "power.h"
#include "wifi.h"

static const char *TAG = "stats";
#define SAMPLE_MS 10000

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static tab5_stats_t s_now = {.cpu = -1, .chip_c = -273};
static temperature_sensor_handle_t s_tsens;

/* History: sums and counts per 10-minute slot, the slot number since start picks the ring position */
static float s_sum[HIST_COUNT][HIST_SLOTS];
static uint16_t s_cnt[HIST_COUNT][HIST_SLOTS];
static int64_t s_slot = -1;

static int64_t slot_now(void)
{
	return esp_timer_get_time() / 1000000 / HIST_SLOT_SECONDS;
}

/* With s_lock held */
static void hist_add(hist_t h, float v)
{
	int64_t slot = slot_now();
	if (slot != s_slot) { /* clear the slots skipped since the last sample */
		for (int64_t k = s_slot + 1; k <= slot && k <= s_slot + HIST_SLOTS; k++) {
			for (int i = 0; i < HIST_COUNT; i++) {
				s_sum[i][k % HIST_SLOTS] = 0;
				s_cnt[i][k % HIST_SLOTS] = 0;
			}
		}
		if (s_slot < 0 || slot - s_slot > HIST_SLOTS) {
			memset(s_cnt, 0, sizeof s_cnt);
			memset(s_sum, 0, sizeof s_sum);
		}
		s_slot = slot;
	}
	s_sum[h][slot % HIST_SLOTS] += v;
	s_cnt[h][slot % HIST_SLOTS]++;
}

void stats_history(hist_t h, float out[HIST_SLOTS])
{
	portENTER_CRITICAL(&s_lock);
	int64_t slot = s_slot < 0 ? slot_now() : s_slot;
	for (int i = 0; i < HIST_SLOTS; i++) {
		int64_t k = slot - (HIST_SLOTS - 1) + i;
		int r = (int)(((k % HIST_SLOTS) + HIST_SLOTS) % HIST_SLOTS);
		out[i] = k >= 0 && s_cnt[h][r] ? s_sum[h][r] / s_cnt[h][r] : -1;
	}
	portEXIT_CRITICAL(&s_lock);
}

void stats_pi(float cpu)
{
	portENTER_CRITICAL(&s_lock);
	hist_add(HIST_PI_CPU, cpu);
	portEXIT_CRITICAL(&s_lock);
}

tab5_stats_t stats_tab5(void)
{
	portENTER_CRITICAL(&s_lock);
	tab5_stats_t t = s_now;
	portEXIT_CRITICAL(&s_lock);
	return t;
}

/* Busy share of both cores since the last call: 1 - idle time / wall time (FreeRTOS run-time stats) */
static int cpu_busy(void)
{
#if configGENERATE_RUN_TIME_STATS
	static uint32_t idle_prev[portNUM_PROCESSORS];
	static int64_t t_prev;
	static bool have;
	int64_t t = esp_timer_get_time();
	uint64_t idle = 0;
	for (int i = 0; i < portNUM_PROCESSORS; i++) {
		uint32_t now = (uint32_t)ulTaskGetIdleRunTimeCounterForCore(i);
		idle += (uint32_t)(now - idle_prev[i]); /* the counter is 32-bit microseconds: wraps every 71 min */
		idle_prev[i] = now;
	}
	int64_t wall = (t - t_prev) * portNUM_PROCESSORS;
	t_prev = t;
	if (!have || wall <= 0) {
		have = true;
		return -1;
	}
	int busy = 100 - (int)(idle * 100 / wall);
	return busy < 0 ? 0 : busy > 100 ? 100 : busy;
#else
	return -1;
#endif
}

static void stats_task(void *arg)
{
	for (;;) {
		tab5_stats_t t = {.cpu = cpu_busy(), .chip_c = -273};
		if (s_tsens) {
			float c;
			if (temperature_sensor_get_celsius(s_tsens, &c) == ESP_OK) {
				t.chip_c = c;
			}
		}
		t.mhz = power_cpu_mhz();
		t.ram_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
		t.ram_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
		t.psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
		wifi_ap_record_t ap;
		/* only while connected: asking the C6 before its link is up made esp_hosted free a buffer twice */
		t.rssi = tab5_wifi_state() == WIFI_STATE_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
		t.uptime_s = esp_timer_get_time() / 1000000;
		batt_info_t b = battery_info();

		portENTER_CRITICAL(&s_lock);
		s_now = t;
		if (t.cpu >= 0) {
			hist_add(HIST_TAB5_CPU, t.cpu);
		}
		if (b.percent >= 0) {
			hist_add(HIST_TAB5_BATT, b.percent);
		}
		portEXIT_CRITICAL(&s_lock);
		vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
	}
}

void stats_start(void)
{
	temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 100);
	if (temperature_sensor_install(&cfg, &s_tsens) != ESP_OK || temperature_sensor_enable(s_tsens) != ESP_OK) {
		ESP_LOGW(TAG, "no chip temperature");
		s_tsens = NULL;
	}
	/* Stack in PSRAM: internal RAM is scarce, and this task never writes to flash */
	if (xTaskCreatePinnedToCoreWithCaps(stats_task, "stats", 4096, NULL, 2, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM) !=
	    pdPASS) {
		ESP_LOGW(TAG, "no stats task");
	}
}
