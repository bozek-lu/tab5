#include "sdcard.h"

#include <stdio.h>

#include "bsp/m5stack_tab5.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sdcard";
static bool s_mounted;
static esp_err_t s_err = ESP_ERR_INVALID_STATE;

void sdcard_start(void)
{
	/* The C6 Wi-Fi already holds the SD host on slot 1; the card uses slot 0. A failed mount only
	 * releases slot 0, so Wi-Fi keeps working without a card. */
	/* A format is asked for over the web (POST /sd/format) and done here on the next boot, with a
	 * single mount attempt; it only happens when the card has no usable FAT file system. */
	uint8_t format = 0;
	nvs_handle_t nvs;
	if (nvs_open("sdcard", NVS_READWRITE, &nvs) == ESP_OK) {
		if (nvs_get_u8(nvs, "format", &format) == ESP_OK) {
			nvs_erase_key(nvs, "format");
			nvs_commit(nvs);
		}
		nvs_close(nvs);
	}
	const esp_vfs_fat_sdmmc_mount_config_t mount = {
		.format_if_mount_failed = format != 0,
		.max_files = 5,
		.allocation_unit_size = 32 * 1024,
	};
	bsp_sdcard_cfg_t cfg = {.mount = &mount};
	if (format) {
		ESP_LOGW(TAG, "formatting the card if it has no FAT file system (this can take a while)");
	}
	s_err = bsp_sdcard_sdmmc_mount(&cfg);
	s_mounted = s_err == ESP_OK;
	if (s_mounted) {
		sdmmc_card_t *card = bsp_sdcard_get_handle();
		ESP_LOGI(TAG, "card \"%s\" mounted at %s, %llu MB", card->cid.name, BSP_SD_MOUNT_POINT,
		         (unsigned long long)card->csd.capacity * card->csd.sector_size / (1024 * 1024));
	} else {
		ESP_LOGW(TAG, "no card mounted: %s", esp_err_to_name(s_err));
	}
}

void sdcard_request_format(void)
{
	nvs_handle_t nvs;
	if (nvs_open("sdcard", NVS_READWRITE, &nvs) == ESP_OK) {
		nvs_set_u8(nvs, "format", 1);
		nvs_commit(nvs);
		nvs_close(nvs);
	}
}

bool sdcard_mounted(void)
{
	return s_mounted;
}

void sdcard_status(char *out, size_t size)
{
	if (!s_mounted) {
		snprintf(out, size, "sd none (%s)\n", esp_err_to_name(s_err));
		return;
	}
	sdmmc_card_t *card = bsp_sdcard_get_handle();
	uint64_t total = 0, free_bytes = 0;
	esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes);
	snprintf(out, size, "sd \"%s\" %llu MB, %llu MB free (GET /sd/)\n", card->cid.name,
	         (unsigned long long)total / (1024 * 1024), (unsigned long long)free_bytes / (1024 * 1024));
}
