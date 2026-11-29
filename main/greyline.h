#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "map_data.h"

// Builds the day and night base maps in PSRAM. Call once before greyline_render().
esp_err_t greyline_init(void);

// Renders the day/night map into dst (MAP_W x MAP_H RGB565) for the given subsolar point.
// With have_sun false the whole map is drawn in daylight (used before the clock is set).
void greyline_render(uint16_t *dst, bool have_sun, double sun_lat_deg, double sun_lon_deg);

// Screen pixel position on the map for a latitude/longitude.
static inline void greyline_project(double lat, double lon, int *x, int *y)
{
    *x = (int)((lon + 180.0) / 360.0 * MAP_W);
    *y = (int)((90.0 - lat) / 180.0 * MAP_H);
    if (*x >= MAP_W) *x -= MAP_W;
    if (*x < 0) *x += MAP_W;
    if (*y >= MAP_H) *y = MAP_H - 1;
    if (*y < 0) *y = 0;
}
