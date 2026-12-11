/* Home dashboard screen (1280x720 landscape), laid out after docs/home.png (the design mockup). LVGL lock must be held. */
#pragma once

#include "homepi.h"

void ui_home_create(void);
void ui_home_update(const homepi_data_t *d);
