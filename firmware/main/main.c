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
#include "offline.h"
#include "nvs_flash.h"
#include "orient.h"
#include "battery.h"
#include "power.h"
#include "practice.h"
#include "crash.h"
#include "events.h"
#include "esp_app_desc.h"
#include "nvs.h"
#include <stdlib.h>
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
		/* the log is lost with the restart: leave the reason for the next start's event */
		char why[100];
		snprintf(why, sizeof why, "%s did not get online: Wi-Fi state %d, reason %d",
		         esp_app_get_description()->version, (int)tab5_wifi_state(), tab5_wifi_last_reason());
		nvs_handle_t h;
		if (nvs_open("events", NVS_READWRITE, &h) == ESP_OK) {
			nvs_set_str(h, "why", why);
			nvs_commit(h);
			nvs_close(h);
		}
		esp_restart();
	}
}

/* After Wi-Fi, because both use the SD host (C6 on slot 1, card on slot 0). Puts the last known data on the screen. */
static void card_start(void)
{
	static cJSON *saved[SRC_COUNT];
	static time_t at[SRC_COUNT];
	sdcard_start();
	events_sd_ready();
	crash_sd_ready();
	offline_start(saved, at);
	bsp_display_lock(0);
	homepi_restore(&s_docs, saved, at);
	ui_refresh();
	bsp_display_unlock();
}

static TaskHandle_t s_homepi_task;

/* POST /refresh: homepi has a new list of reminders, or Pandora sent something */
void homepi_poke(void)
{
	if (s_homepi_task) {
		xTaskNotifyGive(s_homepi_task);
	}
}

/* Wait, but read the reminders and Pandora's messages at once when homepi says they changed (also during practice) */
static void wait_or_poke(uint32_t ms)
{
	TickType_t start = xTaskGetTickCount(), all = pdMS_TO_TICKS(ms), gone;
	while ((gone = xTaskGetTickCount() - start) < all) {
		if (ulTaskNotifyTake(pdTRUE, all - gone)) {
			static const homepi_src_t SRC[] = {SRC_REMINDERS, SRC_PANDORA};
			for (int i = 0; i < 2; i++) {
				cJSON *fresh[SRC_COUNT];
				bool tried[SRC_COUNT];
				homepi_fetch_one(SRC[i], fresh, tried);
				bsp_display_lock(0);
				homepi_merge(&s_docs, fresh, tried); /* ui.c looks at them twice a second */
				bsp_display_unlock();
			}
		}
	}
}

static void homepi_task(void *arg)
{
	bool server = false, card = false;
	while (true) {
		if (tab5_wifi_state() != WIFI_STATE_CONNECTED) {
			check_new_build(false);
			tab5_wifi_watch();
			if (!card && esp_timer_get_time() > OFFLINE_MOUNT_SECONDS * 1000000LL) {
				card = true; /* no network, perhaps for long: the card has the last data */
				card_start();
			}
			vTaskDelay(pdMS_TO_TICKS(1000));
			continue;
		}
		if (!server) {
			server = remote_start() == ESP_OK;
		}
		if (!card) {
			card = true;
			card_start();
		}
		check_new_build(server);
		/* The dashboard is covered during practice: leave memory and Wi-Fi to the piano */
		if (practice_active() && s_docs.doc[SRC_SONGS] && !s_docs.saved[SRC_SONGS]) {
			wait_or_poke(1000);
			continue;
		}

		cJSON *fresh[SRC_COUNT];
		bool tried[SRC_COUNT];
		homepi_fetch(fresh, tried);
		bsp_display_lock(0);
		homepi_merge(&s_docs, fresh, tried);
		ui_refresh();
		bsp_display_unlock();
		ESP_LOGI(TAG, "homepi data updated (free heap %u, internal %u, DMA %u, lowest %u, largest block %u)",
		         (unsigned)esp_get_free_heap_size(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
		         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
		         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
		         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
		offline_save(&s_docs);
		if (!s_docs.failed[SRC_SONGS] && !s_docs.saved[SRC_SONGS]) {
			offline_sync_songs(s_docs.doc[SRC_SONGS]);
		}
		wait_or_poke(REFRESH_SECONDS * 1000);
	}
}

/* JSON documents are thousands of tiny pieces, and malloc keeps pieces up to 64 bytes in internal memory: the
 * dashboard's data took so much of it that 632 bytes were left while a new copy arrived. All of it goes to PSRAM. */
static void *json_malloc(size_t size)
{
	return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* Internal memory is small and shared by Wi-Fi, SD card and camera; the drivers that fail for lack of it say little */
static void alloc_failed(size_t size, uint32_t caps, const char *function)
{
	ESP_DRAM_LOGE("memory", "no room for %u bytes (caps 0x%x) in %s", (unsigned)size, (unsigned)caps, function);
}

/* If the screen's lock cannot be had for half a minute the drawing task hangs (it can wait forever for the
 * PPA), and with it touch, data and in the end the web server. Only a restart helps. */
static void screen_watch_task(void *arg)
{
	while (true) {
		vTaskDelay(pdMS_TO_TICKS(10000));
		if (!bsp_display_lock(30000)) {
			events_add("crash", "The screen froze, restarting");
			vTaskDelay(pdMS_TO_TICKS(500));
			esp_restart();
		}
		bsp_display_unlock();
	}
}

/* "started" event, or "updated" when the version changed since the last start */
static void log_boot_event(void)
{
	const char *why = crash_summary(); /* e.g. "hardware watchdog after 2 h 5 min up" */
	const char *ver = esp_app_get_description()->version;
	char old[32] = "", failed[100] = "";
	nvs_handle_t h;
	if (nvs_open("events", NVS_READWRITE, &h) == ESP_OK) {
		size_t len = sizeof old;
		nvs_get_str(h, "ver", old, &len);
		len = sizeof failed;
		if (nvs_get_str(h, "why", failed, &len) == ESP_OK) {
			nvs_erase_key(h, "why");
		}
		nvs_set_str(h, "ver", ver);
		nvs_commit(h);
		nvs_close(h);
	}
	if (failed[0]) {
		events_add("update_failed", "Went back to %s: %s", ver, failed);
	} else if (old[0] && strcmp(old, ver) != 0) {
		events_add("updated", "Firmware %s (was %s)", ver, old);
	} else {
		events_add(crash_happened() ? "crash" : "started", "Started (%s), firmware %s", why, ver);
	}
	if (crash_happened()) {
		crash_set_event(events_last()); /* the report on the SD card gets the same number */
	}
}

void app_main(void)
{
	crash_init(); /* before anything logs: takes what the previous start left in LP memory */
	remote_log_init();
	heap_caps_register_failed_alloc_callback(alloc_failed);
	power_init();
	cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = json_malloc, .free_fn = free});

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
	xTaskCreate(homepi_task, "homepi", 8192, NULL, 4, &s_homepi_task);
	xTaskCreate(screen_watch_task, "screen_watch", 5120, NULL, 3, NULL);
}
