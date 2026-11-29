#include "radar.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "nvs.h"
#include "station.h"
#include "timesrc.h"

static const char *TAG = "radar";

#define REFRESH_S (5 * 60)   // NWS updates the loops every few minutes

// RIDGE regional sectors and a rough centre for each, to pick the one covering the station.
static const struct { const char *id, *name; float lat, lon; } s_regions[] = {
    {"PACNORTHWEST", "Pacific Northwest", 45.0f, -120.5f},
    {"PACSOUTHWEST", "Pacific Southwest", 36.0f, -118.5f},
    {"NORTHROCKIES", "Northern Rockies", 44.5f, -109.0f},
    {"SOUTHROCKIES", "Southern Rockies", 35.5f, -108.0f},
    {"UPPERMISSVLY", "Upper Mississippi Valley", 44.0f, -96.5f},
    {"SOUTHPLAINS", "Southern Plains", 33.0f, -99.5f},
    {"CENTGRLAKES", "Central Great Lakes", 42.0f, -86.0f},
    {"SOUTHMISSVLY", "Southern Mississippi Valley", 34.0f, -90.5f},
    {"NORTHEAST", "Northeast", 42.5f, -74.5f},
    {"SOUTHEAST", "Southeast", 31.0f, -83.0f},
    {"ALASKA", "Alaska", 63.0f, -150.0f},
    {"HAWAII", "Hawaii", 20.5f, -157.0f},
    {"CARIB", "Caribbean", 18.2f, -66.5f},
    {"GUAM", "Guam", 13.4f, 144.8f},
};
#define NREGIONS (int)(sizeof(s_regions) / sizeof(s_regions[0]))

typedef struct {
    uint8_t *data;       // latest loop for this view (owned here; the UI gets copies)
    size_t len;
    time_t at;
    char key[16];        // which site/region it is, so a grid change invalidates it
    uint32_t gen;
} cache_t;

static cache_t s_cache[RADAR_VIEWS];
static uint32_t s_taken_gen[RADAR_VIEWS];
static SemaphoreHandle_t s_lock, s_wake;
static volatile bool s_active, s_force;
static volatile radar_view_t s_view = RADAR_LOCAL;
static volatile radar_state_t s_state = RADAR_IDLE;

static double dist_km(double lat1, double lon1, double lat2, double lon2)
{
    const double r = M_PI / 180.0;
    double c = sin(lat1 * r) * sin(lat2 * r) + cos(lat1 * r) * cos(lat2 * r) * cos((lon2 - lon1) * r);
    return 6371.0 * acos(c > 1 ? 1 : c < -1 ? -1 : c);
}

const nexrad_site_t *radar_site(double *km)
{
    double lat, lon;
    if (!station_latlon(&lat, &lon)) return NULL;
    const nexrad_site_t *best = NULL;
    double best_km = 1e9;
    for (int i = 0; i < nexrad_site_count; i++) {
        double d = dist_km(lat, lon, nexrad_sites[i].lat, nexrad_sites[i].lon);
        if (d < best_km) {
            best_km = d;
            best = &nexrad_sites[i];
        }
    }
    if (km) *km = best_km;
    return best;
}

static int region_index(void)
{
    double lat, lon;
    if (!station_latlon(&lat, &lon)) return 6;   // Central Great Lakes as a harmless default
    int best = 0;
    double best_km = 1e9;
    for (int i = 0; i < NREGIONS; i++) {
        double d = dist_km(lat, lon, s_regions[i].lat, s_regions[i].lon);
        if (d < best_km) {
            best_km = d;
            best = i;
        }
    }
    return best;
}

// The RIDGE file name for a view at the current grid.
static void view_key(radar_view_t v, char *key, size_t n)
{
    const nexrad_site_t *site;
    switch (v) {
    case RADAR_LOCAL: site = radar_site(NULL); strlcpy(key, site ? site->id : "", n); break;
    case RADAR_REGION: strlcpy(key, s_regions[region_index()].id, n); break;
    default: strlcpy(key, "CONUS", n); break;
    }
}

void radar_view_name(radar_view_t v, char *buf, size_t n)
{
    const nexrad_site_t *site;
    switch (v) {
    case RADAR_LOCAL:
        site = radar_site(NULL);
        snprintf(buf, n, "%s  %s", site ? site->id : "?", site ? site->name : "");
        break;
    case RADAR_REGION: strlcpy(buf, s_regions[region_index()].name, n); break;
    default: strlcpy(buf, "Continental US", n); break;
    }
}

static void fetch(radar_view_t v)
{
    char key[16], url[112];
    view_key(v, key, sizeof(key));
    if (!key[0]) return;
    snprintf(url, sizeof(url), "https://radar.weather.gov/ridge/standard/%s_loop.gif", key);
    s_state = RADAR_LOADING;
    char *body = NULL;
    size_t len = 0;
    if (!http_get(url, &body, &len)) {
        s_state = RADAR_FAILED;
        return;
    }
    if (len < 10 || memcmp(body, "GIF8", 4) != 0) {
        ESP_LOGW(TAG, "%s: not a GIF", url);
        heap_caps_free(body);
        s_state = RADAR_FAILED;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cache_t *c = &s_cache[v];
    heap_caps_free(c->data);
    c->data = (uint8_t *)body;
    c->len = len;
    c->at = time(NULL);
    strlcpy(c->key, key, sizeof(c->key));
    c->gen++;
    xSemaphoreGive(s_lock);
    s_state = RADAR_IDLE;
    ESP_LOGI(TAG, "%s loop: %u KB", key, (unsigned)(len / 1024));
}

// Why the cached loop for v needs replacing: NULL if it's still good.
static const char *fetch_reason(radar_view_t v)
{
    char key[16];
    view_key(v, key, sizeof(key));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const cache_t *c = &s_cache[v];
    const char *why = !c->data ? "none cached"
                      : strcmp(c->key, key) != 0 ? "different site"
                      : time(NULL) - c->at >= REFRESH_S ? "over 5 min old"
                      : NULL;
    xSemaphoreGive(s_lock);
    return why;
}

static void radar_task(void *arg)
{
    for (;;) {
        // Sleep until the page opens, a view is picked or a refresh asked for; while open,
        // wake now and then to keep the current view fresh.
        xSemaphoreTake(s_wake, s_active ? pdMS_TO_TICKS(30 * 1000) : portMAX_DELAY);
        if (!s_active || net_state() != NET_CONNECTED || !timesrc_clock_ok()) continue;
        radar_view_t v = s_view;
        const char *why = s_force ? "refresh tapped" : fetch_reason(v);
        if (why) {
            s_force = false;
            ESP_LOGI(TAG, "fetching view %d: %s", (int)v, why);
            fetch(v);
        }
    }
}

void radar_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_wake = xSemaphoreCreateBinary();
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "radv", &v) == ESP_OK && v < RADAR_VIEWS) s_view = v;
        nvs_close(h);
    }
    xTaskCreate(radar_task, "radar", 6144, NULL, 3, NULL);
}

void radar_set_view(radar_view_t v)
{
    if (v >= RADAR_VIEWS) return;
    s_view = v;
    s_taken_gen[v] = 0;   // hand the cached loop (if any) to the UI again
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "radv", (uint8_t)v);
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(s_wake);
}

radar_view_t radar_view(void) { return s_view; }

void radar_set_active(bool active)
{
    s_active = active;
    if (active) xSemaphoreGive(s_wake);
}

void radar_refresh(void)
{
    s_force = true;
    xSemaphoreGive(s_wake);
}

bool radar_take(uint8_t **data, size_t *len, time_t *at, radar_view_t *view)
{
    if (!s_lock) return false;
    radar_view_t v = s_view;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cache_t *c = &s_cache[v];
    bool got = c->data && c->gen != s_taken_gen[v];
    if (got) {
        *data = heap_caps_malloc(c->len, MALLOC_CAP_SPIRAM);
        got = *data != NULL;
        if (got) {
            memcpy(*data, c->data, c->len);
            *len = c->len;
            *at = c->at;
            *view = v;
            s_taken_gen[v] = c->gen;
        }
    }
    xSemaphoreGive(s_lock);
    return got;
}

radar_state_t radar_state(void) { return s_state; }
