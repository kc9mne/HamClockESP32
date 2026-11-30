#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// User preferences set on the Settings page, kept in NVS: time zone, 12/24-hour local time,
// km or miles, backlight brightness and night dimming. Defaults come from config.h.
// Setters are for the LVGL task.

typedef struct {
    const char *name;   // "Central (US)"
    const char *posix;  // "CST6CDT,M3.2.0,M11.1.0"
} settings_tz_t;

extern const settings_tz_t settings_zones[];
extern const int settings_zone_count;

// Loads the saved settings and applies the time zone. Call after nvs_flash_init().
void settings_load(void);

int settings_tz(void);                 // index into settings_zones
void settings_set_tz(int idx);
bool settings_12h(void);
void settings_set_12h(bool on);
bool settings_miles(void);
void settings_set_miles(bool on);
uint8_t settings_brightness(void);     // 5-100 %
void settings_set_brightness(uint8_t pct);
bool settings_dim(void);               // dim the backlight while it's dark at the station
void settings_set_dim(bool on);
uint8_t settings_dim_brightness(void); // 1-100 %
void settings_set_dim_brightness(uint8_t pct);

// Bumped by every change, so screens know to redraw.
uint32_t settings_generation(void);

// A distance in the chosen unit, rounded, and that unit's short name ("km" / "mi").
int settings_dist(double km);
const char *settings_dist_unit(void);

// Local time of day: "18:05", or "6:05p" in 12-hour mode.
void settings_fmt_hm(char *buf, size_t n, time_t t);
