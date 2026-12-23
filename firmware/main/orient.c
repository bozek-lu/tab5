#include "orient.h"

#include <math.h>

#include "bmi270.h"
#include "bsp/m5stack_tab5.h"
#include "config.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "orient";

static bmi270_handle_t *s_imu;
static volatile int s_rotation = -1;
static volatile bool s_face_down;
static volatile float s_ax, s_ay, s_az;

/*
 * Which screen rotation goes with gravity along each IMU axis. The panel's native orientation is
 * portrait (720x1280); rotation 90/270 is landscape. Set from tests on the real device.
 */
static int rotation_for(float ax, float ay)
{
	const float on = 0.55f, margin = 0.2f;
	if (fabsf(ax) > on && fabsf(ax) > fabsf(ay) + margin) {
		return ax > 0 ? IMU_ROT_X_POS : IMU_ROT_X_NEG;
	}
	if (fabsf(ay) > on && fabsf(ay) > fabsf(ax) + margin) {
		return ay > 0 ? IMU_ROT_Y_POS : IMU_ROT_Y_NEG;
	}
	return -1; /* flat or in between: keep the current rotation */
}

/* Gravity straight through the screen for 1 s = put down on it; clearly lifted for 0.6 s = picked up */
static void face_down_update(float az)
{
	static int same;
	float down = az * IMU_FACE_DOWN_Z;
	bool change = s_face_down ? down < 0.6f : down > 0.85f;
	same = change ? same + 1 : 0;
	if (same >= (s_face_down ? 3 : 5)) {
		same = 0;
		s_face_down = !s_face_down;
		ESP_LOGI(TAG, "%s (accel z %.2f)", s_face_down ? "face down" : "picked up", az);
	}
}

static void orient_task(void *arg)
{
	int candidate = -1, same = 0;
	while (true) {
		float x, y, z;
		if (bmi270_get_acce_data(s_imu, &x, &y, &z) == ESP_OK) {
			s_ax = x;
			s_ay = y;
			s_az = z;
			face_down_update(z);
			int r = rotation_for(x, y);
			same = (r == candidate) ? same + 1 : 0;
			candidate = r;
			/* about 1 s steady before turning the screen */
			if (r >= 0 && same >= 5 && r != s_rotation) {
				ESP_LOGI(TAG, "accel x %.2f y %.2f z %.2f -> rotation %d", x, y, z, r);
				s_rotation = r;
			}
		}
		vTaskDelay(pdMS_TO_TICKS(200));
	}
}

esp_err_t orient_start(void)
{
	bmi270_driver_config_t drv = {
		.addr = BMI270_I2C_ADDRESS_L,
		.interface = BMI270_USE_I2C,
		.i2c_bus = bsp_i2c_get_handle(),
	};
	esp_err_t err = bmi270_create(&drv, &s_imu);
	if (err == ESP_OK) {
		bmi270_config_t cfg = {
			.acce_odr = BMI270_ACC_ODR_25_HZ,
			.acce_range = BMI270_ACC_RANGE_2_G,
			.gyro_odr = BMI270_GYR_ODR_25_HZ,
			.gyro_range = BMI270_GYR_RANGE_250_DPS,
		};
		err = bmi270_start(s_imu, &cfg);
	}
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "BMI270 did not start: %s (screen stays in landscape)", esp_err_to_name(err));
		return err;
	}
	xTaskCreate(orient_task, "orient", 3072, NULL, 3, NULL);
	return ESP_OK;
}

int orient_rotation(void)
{
	return s_rotation;
}

bool orient_face_down(void)
{
	return s_face_down;
}

void orient_accel(float *x, float *y, float *z)
{
	*x = s_ax;
	*y = s_ay;
	*z = s_az;
}
