#include "jpegenc.h"

#include "bsp/m5stack_tab5.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static jpeg_encoder_handle_t s_enc;
static SemaphoreHandle_t s_lock;
static portMUX_TYPE s_init_lock = portMUX_INITIALIZER_UNLOCKED;

static esp_err_t ensure(void)
{
	if (!s_lock) {
		SemaphoreHandle_t m = xSemaphoreCreateMutex();
		portENTER_CRITICAL(&s_init_lock);
		if (!s_lock) {
			s_lock = m;
			m = NULL;
		}
		portEXIT_CRITICAL(&s_init_lock);
		if (m) {
			vSemaphoreDelete(m);
		}
	}
	return s_lock ? ESP_OK : ESP_ERR_NO_MEM;
}

void *jpegenc_alloc_in(size_t size)
{
	const jpeg_encode_memory_alloc_cfg_t cfg = {.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER};
	size_t got;
	return jpeg_alloc_encoder_mem(size, &cfg, &got);
}

void *jpegenc_alloc_out(size_t size, size_t *got)
{
	const jpeg_encode_memory_alloc_cfg_t cfg = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
	return jpeg_alloc_encoder_mem(size, &cfg, got);
}

esp_err_t jpegenc_encode(const jpeg_encode_cfg_t *cfg, const uint8_t *in, uint32_t in_size, uint8_t *out,
                         uint32_t out_cap, uint32_t *out_size)
{
	esp_err_t err = ensure();
	if (err != ESP_OK) {
		return err;
	}
	/* The JPEG encoder, the screen rotation (PPA) and the copy to the panel share the 2D DMA. Together they
	 * once lost a transfer: the encoder timed out and the rotation, which waits forever, froze the screen
	 * and everything that waits for it. So encode only while LVGL is not drawing (its lock). */
	if (!bsp_display_lock(2000)) {
		return ESP_ERR_TIMEOUT;
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	if (!s_enc) {
		const jpeg_encode_engine_cfg_t ecfg = {.timeout_ms = 500};
		err = jpeg_new_encoder_engine(&ecfg, &s_enc);
	}
	if (err == ESP_OK) {
		err = jpeg_encoder_process(s_enc, cfg, in, in_size, out, out_cap, out_size);
	}
	xSemaphoreGive(s_lock);
	bsp_display_unlock();
	return err;
}
