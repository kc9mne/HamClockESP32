#pragma once
#include "esp_err.h"

// Builds the clock screen and starts its update timers. Takes the LVGL lock itself.
esp_err_t ui_start(void);

// The greyline map image (shared with other pages that show a small copy of it).
#include "lvgl.h"
const lv_image_dsc_t *ui_map_image(void);
