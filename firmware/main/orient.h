/* Device orientation from the Tab5's BMI270 accelerometer. */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

/** Start reading the IMU (after the display, which sets up I2C). */
esp_err_t orient_start(void);

/** Screen rotation (0/90/180/270) matching how the device is held, or -1 if unknown (lying flat). */
int orient_rotation(void);

/** True while the device lies on its screen (after about a second, so a turn in the hands does not count). */
bool orient_face_down(void);

/** Last raw reading in g, for logs. */
void orient_accel(float *x, float *y, float *z);
