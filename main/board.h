#pragma once
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

// Board-level bits of the CrowPanel Advanced 5" (ESP32-P4): the shared I2C bus (touch controller
// and the STC8 helper MCU) and the backlight, which the STC8 drives as PWM.

esp_err_t board_i2c_init(void);
i2c_master_bus_handle_t board_i2c_bus(void);

// 0-100 %
esp_err_t board_backlight(uint8_t percent);
