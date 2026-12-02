#pragma once
#include "esp_err.h"

// Builds the clock screen and starts its update timers. Takes the LVGL lock itself.
esp_err_t ui_start(void);

// The greyline map image (shared with other pages that show a small copy of it).
#include "lvgl.h"
const lv_image_dsc_t *ui_map_image(void);

// lv_label_set_text_fmt with the C library's formatter. LVGL's own is built without float
// support (LV_USE_FLOAT off): there %f is skipped and every argument after it is misread.
void ui_label_printf(lv_obj_t *label, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
