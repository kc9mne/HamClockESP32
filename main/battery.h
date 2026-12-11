#pragma once
#include <stdbool.h>
#include <stdint.h>

// Battery on the board's BAT connector, measured by the STC8 helper MCU.
typedef struct {
    bool present;      // a cell is connected
    int mv;            // smoothed battery voltage
    int percent;       // estimated charge, 0-100
    bool charging;     // on USB, charging
    bool full;         // on USB, charge finished
    uint8_t state;     // the STC8's raw value: 1 charging, 3 on battery (both seen on the 10.1");
                       // 2 taken to be "charged" (the charger's DONE pin), not yet seen
} battery_t;

void battery_start(void);   // after board_i2c_init()
battery_t battery_get(void);
