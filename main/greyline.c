#include "greyline.h"

#include <math.h>
#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "greyline";

#define DEG2RAD(x) ((x) * (M_PI / 180.0))

// Twilight band: full daylight above 0 deg solar altitude, full night below -12 deg (nautical).
#define TWILIGHT_DEG 12.0

static uint16_t *s_day, *s_night;
static float s_cos_col[MAP_W], s_sin_col[MAP_W];
static float s_sin_lat[MAP_H], s_cos_lat[MAP_H];

typedef struct { uint8_t r, g, b; } rgb_t;

static inline uint16_t rgb565(rgb_t c)
{
    return (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3));
}

static rgb_t mix(rgb_t a, rgb_t b, float t)
{
    return (rgb_t){
        (uint8_t)(a.r + (b.r - a.r) * t),
        (uint8_t)(a.g + (b.g - a.g) * t),
        (uint8_t)(a.b + (b.b - a.b) * t),
    };
}

// Land colour by absolute latitude: tropical green, drier mid-latitudes, temperate, tundra.
static rgb_t land_day(float abs_lat)
{
    static const struct { float lat; rgb_t c; } stops[] = {
        {0, {52, 128, 56}}, {18, {74, 132, 58}}, {28, {150, 140, 88}},
        {38, {110, 130, 70}}, {55, {62, 110, 60}}, {66, {120, 130, 100}}, {90, {150, 155, 140}},
    };
    for (size_t i = 1; i < sizeof(stops) / sizeof(stops[0]); i++) {
        if (abs_lat <= stops[i].lat) {
            float t = (abs_lat - stops[i - 1].lat) / (stops[i].lat - stops[i - 1].lat);
            return mix(stops[i - 1].c, stops[i].c, t);
        }
    }
    return stops[0].c;
}

static void base_colours(uint8_t cls, float abs_lat, bool grid, rgb_t *day, rgb_t *night)
{
    const rgb_t ocean_d = {24, 70, 132}, ocean_n = {6, 12, 30};
    const rgb_t lake_d = {58, 120, 184}, lake_n = {12, 24, 52};
    const rgb_t ice_d = {226, 234, 240}, ice_n = {52, 60, 76};
    const rgb_t land_n = {20, 32, 28};
    const rgb_t coast_n = {78, 96, 112};

    switch (cls) {
    case MAP_LAND: *day = land_day(abs_lat); *night = land_n; break;
    case MAP_ICE: *day = ice_d; *night = ice_n; break;
    case MAP_COAST: *day = mix(land_day(abs_lat), (rgb_t){0, 0, 0}, 0.35f); *night = coast_n; break;
    case MAP_LAKE: *day = lake_d; *night = lake_n; break;
    default: *day = ocean_d; *night = ocean_n; break;
    }
    if (grid) {
        *day = mix(*day, (rgb_t){255, 255, 255}, 0.18f);
        *night = mix(*night, (rgb_t){140, 160, 200}, 0.18f);
    }
}

esp_err_t greyline_init(void)
{
    size_t bytes = MAP_W * MAP_H * sizeof(uint16_t);
    s_day = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    s_night = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!s_day || !s_night) {
        return ESP_ERR_NO_MEM;
    }

    // Graticule every 30 degrees.
    bool grid_col[MAP_W] = {0}, grid_row[MAP_H] = {0};
    for (int lon = -150; lon <= 150; lon += 30) {
        grid_col[(int)lround((lon + 180.0) / 360.0 * MAP_W)] = true;
    }
    for (int lat = -60; lat <= 60; lat += 30) {
        grid_row[(int)lround((90.0 - lat) / 180.0 * MAP_H)] = true;
    }

    for (int y = 0; y < MAP_H; y++) {
        double lat = 90.0 - (y + 0.5) * 180.0 / MAP_H;
        s_sin_lat[y] = (float)sin(DEG2RAD(lat));
        s_cos_lat[y] = (float)cos(DEG2RAD(lat));
        for (int x = 0; x < MAP_W; x++) {
            rgb_t d, n;
            base_colours(map_class_at(x, y), (float)fabs(lat), grid_col[x] || grid_row[y], &d, &n);
            s_day[y * MAP_W + x] = rgb565(d);
            s_night[y * MAP_W + x] = rgb565(n);
        }
    }
    ESP_LOGI(TAG, "base maps ready");
    return ESP_OK;
}

// Blend two RGB565 pixels, f in 0..32 (0 = a, 32 = b).
static inline uint16_t blend565(uint16_t a, uint16_t b, uint32_t f)
{
    uint32_t aa = (a | ((uint32_t)a << 16)) & 0x07E0F81F;
    uint32_t bb = (b | ((uint32_t)b << 16)) & 0x07E0F81F;
    uint32_t r = ((aa * (32 - f) + bb * f) >> 5) & 0x07E0F81F;
    return (uint16_t)(r | (r >> 16));
}

void greyline_render(uint16_t *dst, bool have_sun, double sun_lat_deg, double sun_lon_deg)
{
    int64_t t0 = esp_timer_get_time();
    if (!have_sun) {
        for (int i = 0; i < MAP_W * MAP_H; i++) {
            dst[i] = s_day[i];
        }
        return;
    }

    // cos(lon - sun_lon) for each column, via the angle-difference identity.
    float cs = (float)cos(DEG2RAD(sun_lon_deg)), ss = (float)sin(DEG2RAD(sun_lon_deg));
    for (int x = 0; x < MAP_W; x++) {
        double lon = -180.0 + (x + 0.5) * 360.0 / MAP_W;
        s_cos_col[x] = (float)cos(DEG2RAD(lon));
        s_sin_col[x] = (float)sin(DEG2RAD(lon));
    }
    float sd = (float)sin(DEG2RAD(sun_lat_deg)), cd = (float)cos(DEG2RAD(sun_lat_deg));
    const float twilight = (float)sin(DEG2RAD(TWILIGHT_DEG));

    for (int y = 0; y < MAP_H; y++) {
        float a = s_sin_lat[y] * sd;
        float b = s_cos_lat[y] * cd;
        const uint16_t *day = &s_day[y * MAP_W], *night = &s_night[y * MAP_W];
        uint16_t *out = &dst[y * MAP_W];
        for (int x = 0; x < MAP_W; x++) {
            // sine of the sun's altitude at this pixel
            float s = a + b * (s_cos_col[x] * cs + s_sin_col[x] * ss);
            if (s >= 0.0f) {
                out[x] = day[x];
            } else if (s <= -twilight) {
                out[x] = night[x];
            } else {
                out[x] = blend565(day[x], night[x], (uint32_t)(-s / twilight * 32.0f));
            }
        }
    }
    ESP_LOGD(TAG, "rendered in %lld us", esp_timer_get_time() - t0);
}
