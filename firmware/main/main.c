/*
 * Tab5 firmware: home dashboard for homepi.
 * Display + touch from the m5stack_tab5 BSP, Wi-Fi from the onboard ESP32-C6, data from the JSON
 * files the Pi writes for its Homepage dashboard (homepi.c), remote access and OTA in remote.c.
 */
#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "homepi.h"
#include "nvs_flash.h"
#include "orient.h"
#include "battery.h"
#include "power.h"
#include "events.h"
#include "esp_app_desc.h"
#include "nvs.h"
#include <string.h>
#include "remote.h"
#include "sdcard.h"
#include "talk.h"
#include "ui.h"
#include "wifi.h"

static const char *TAG = "tab5";

static homepi_docs_t s_docs; /* read by the UI, changed only with the LVGL lock held */

/*
 * A build that came in over the air stays "pending" until it proves itself: connected to Wi-Fi with
 * the web server running (so the next update can still arrive). If that does not happen within
 * 2 minutes, restart: the bootloader then goes back to the previous build.
 */
static void check_new_build(bool healthy)
{
	static bool done;
	if (done) {
		return;
	}
	esp_ota_img_states_t state;
	if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
	    state != ESP_OTA_IMG_PENDING_VERIFY) {
		done = true;
		return;
	}
	if (healthy) {
		esp_ota_mark_app_valid_cancel_rollback();
		ESP_LOGI(TAG, "new build marked valid");
		done = true;
	} else if (esp_timer_get_time() > 120LL * 1000000) {
		ESP_LOGE(TAG, "new build never got online, rolling back");
		esp_restart();
	}
}

static void homepi_task(void *arg)
{
	bool server = false;
	while (true) {
		if (tab5_wifi_state() != WIFI_STATE_CONNECTED) {
			check_new_build(false);
			vTaskDelay(pdMS_TO_TICKS(1000));
			continue;
		}
		if (!server) {
			server = remote_start() == ESP_OK;
			sdcard_start(); /* after Wi-Fi: both use the SD host (C6 on slot 1, card on slot 0) */
			events_sd_ready();
		}
		check_new_build(server);

		cJSON *fresh[SRC_COUNT];
		bool tried[SRC_COUNT];
		homepi_fetch(fresh, tried);
		bsp_display_lock(0);
		homepi_merge(&s_docs, fresh, tried);
		ui_refresh();
		bsp_display_unlock();
		ESP_LOGI(TAG, "homepi data updated (free heap %u, internal %u)", (unsigned)esp_get_free_heap_size(),
		         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
		vTaskDelay(pdMS_TO_TICKS(REFRESH_SECONDS * 1000));
	}
}

/* "started" event, or "updated" when the version changed since the last start */
static void log_boot_event(void)
{
	static const char *const REASONS[] = {
		[ESP_RST_POWERON] = "power on", [ESP_RST_SW] = "restart", [ESP_RST_PANIC] = "crash",
		[ESP_RST_INT_WDT] = "watchdog", [ESP_RST_TASK_WDT] = "watchdog", [ESP_RST_WDT] = "watchdog",
		[ESP_RST_BROWNOUT] = "power dip", [ESP_RST_DEEPSLEEP] = "wake-up",
	};
	esp_reset_reason_t r = esp_reset_reason();
	const char *why = (size_t)r < sizeof REASONS / sizeof REASONS[0] && REASONS[r] ? REASONS[r] : "unknown reason";
	const char *ver = esp_app_get_description()->version;
	char old[32] = "";
	nvs_handle_t h;
	if (nvs_open("events", NVS_READWRITE, &h) == ESP_OK) {
		size_t len = sizeof old;
		nvs_get_str(h, "ver", old, &len);
		nvs_set_str(h, "ver", ver);
		nvs_commit(h);
		nvs_close(h);
	}
	if (old[0] && strcmp(old, ver) != 0) {
		events_add("updated", "Firmware %s (was %s)", ver, old);
	} else {
		events_add(r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT
		               ? "crash"
		               : "started",
		           "Started (%s), firmware %s", why, ver);
	}
}

void app_main(void)
{
	remote_log_init();
	power_init();

	esp_err_t err = nvs_flash_init();
	if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		ESP_ERROR_CHECK(nvs_flash_erase());
		ESP_ERROR_CHECK(nvs_flash_init());
	}
	log_boot_event();

	bsp_display_cfg_t cfg = {
		.lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
		.buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
		.double_buffer = true,
		/* PSRAM is DMA-capable on the P4: keep the ~200 KB of draw/rotate buffers out of internal RAM */
		.flags = {.buff_dma = true, .buff_spiram = true, .sw_rotate = true},
	};
	cfg.lvgl_port_cfg.task_stack = 16 * 1024; /* TrueType rendering needs more than the default */
	lv_display_t *disp = bsp_display_start_with_config(&cfg);
	if (!disp) {
		ESP_LOGE(TAG, "display did not start");
		return;
	}

	orient_start();
	battery_start();

	bsp_display_lock(0);
	fonts_init();
	ui_init(disp, &s_docs);
	bsp_display_unlock();

	tab5_wifi_start();
	talk_start();
	xTaskCreate(homepi_task, "homepi", 8192, NULL, 4, NULL);
}
