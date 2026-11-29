#pragma once
#include <stdbool.h>
#include <stdint.h>

// Home station identity. Defaults come from config.h; changes made on the touch screen are saved
// to flash and override them.

// Reads saved settings. Call once after nvs_flash_init().
void station_load(void);

const char *station_call(void);   // upper case, e.g. "KC9MNE"
const char *station_grid(void);   // 4 or 6 characters, e.g. "EN52" or "EN52wa"
bool station_latlon(double *lat, double *lon);

// Call from the LVGL task only (it is the single writer and the strings aren't locked).
// Validates, saves and applies a new callsign and grid. Returns false (and changes nothing)
// if either is malformed.
bool station_set(const char *call, const char *grid);

// Bumps on every successful station_set(), so other modules can notice the change.
uint32_t station_generation(void);

bool station_call_valid(const char *call);
bool station_grid_valid(const char *grid);
