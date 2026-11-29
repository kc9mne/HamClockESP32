#pragma once
#include <stdint.h>
#include "esp_err.h"

#define DISPLAY_W 800
#define DISPLAY_H 480

// Brings up I2C, the STC8 helper MCU, the RGB panel and LVGL. Call once at start-up.
esp_err_t display_init(void);

// 0-100 %
esp_err_t display_set_backlight(uint8_t percent);
