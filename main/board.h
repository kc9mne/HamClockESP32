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

// Battery readings from the STC8 helper MCU (both boards). ESP_ERR_NOT_FOUND if it isn't there.
typedef struct {
    uint32_t adc_mv;     // at its ADC pin (after the 39k/100k divider)
    uint32_t bat_mv;     // battery voltage
    uint8_t level;       // its estimate, %
    uint8_t state;       // charge state (see battery.c)
    uint8_t led;         // charge LED state
    uint8_t raw[11];
} board_battery_t;
esp_err_t board_battery(board_battery_t *out);
