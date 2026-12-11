/*
 * Tab5 firmware: home dashboard for homepi.
 * Display + touch come from the m5stack_tab5 BSP, Wi-Fi from the onboard ESP32-C6,
 * data from the JSON files the Pi writes for its Homepage dashboard (see homepi.c).
 */
#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "homepi.h"
#include "nvs_flash.h"
#include "ui_home.h"
#include "wifi.h"

static const char *TAG = "tab5";

static homepi_data_t s_data;

static void homepi_task(void *arg)
{
	while (true) {
		if (tab5_wifi_state() != WIFI_STATE_CONNECTED) {
			vTaskDelay(pdMS_TO_TICKS(1000));
			continue;
		}
		homepi_fetch(&s_data);
		bsp_display_lock(0);
		ui_home_update(&s_data);
		bsp_display_unlock();
		ESP_LOGI(TAG, "homepi data updated (free heap %u, internal %u)", (unsigned)esp_get_free_heap_size(),
		         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
		vTaskDelay(pdMS_TO_TICKS(REFRESH_SECONDS * 1000));
	}
}

void app_main(void)
{
	esp_err_t err = nvs_flash_init();
	if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		ESP_ERROR_CHECK(nvs_flash_erase());
		ESP_ERROR_CHECK(nvs_flash_init());
	}

	bsp_display_cfg_t cfg = {
		.lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
		.buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
		.double_buffer = true,
		.flags = {.buff_dma = true, .buff_spiram = false, .sw_rotate = true},
	};
	cfg.lvgl_port_cfg.task_stack = 16 * 1024; /* TrueType rendering needs more than the default */
	lv_display_t *disp = bsp_display_start_with_config(&cfg);
	if (!disp) {
		ESP_LOGE(TAG, "display did not start");
		return;
	}
	bsp_display_rotate(disp, LV_DISPLAY_ROTATION_90); /* 1280x720 landscape */

	bsp_display_lock(0);
	fonts_init();
	ui_home_create();
	bsp_display_unlock();
	bsp_display_brightness_set(BRIGHTNESS_DAY);

	tab5_wifi_start();
	xTaskCreate(homepi_task, "homepi", 8192, NULL, 4, NULL);
}
