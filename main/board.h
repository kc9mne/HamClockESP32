#pragma once
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

// Board-level bits of the CrowPanel Advanced ESP32-P4 boards: the shared I2C bus (touch controller,
// and on the 5" the STC8 helper MCU that drives the backlight) and the backlight (STC8 PWM on the
// 5", GPIO PWM on the 7"/10.1").

esp_err_t board_i2c_init(void);
i2c_master_bus_handle_t board_i2c_bus(void);

// 0-100 %
esp_err_t board_backlight(uint8_t percent);
