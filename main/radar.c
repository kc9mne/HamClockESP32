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
#include "station.h"
#include "timesrc.h"

static const char *TAG = "radar";

#define REFRESH_S (5 * 60)   // NWS updates the loop every few minutes

static SemaphoreHandle_t s_lock, s_wake;
static volatile bool s_active, s_force;
static volatile radar_state_t s_state = RADAR_IDLE;
static uint8_t *s_ready;            // newest download not yet taken by the UI
static size_t s_ready_len;
static time_t s_ready_at, s_last_fetch;
static const char *s_ready_site;

const nexrad_site_t *radar_site(double *km)
{
    double lat, lon;
    if (!station_latlon(&lat, &lon)) return NULL;
    const double r = M_PI / 180.0;
    const nexrad_site_t *best = NULL;
    double best_km = 1e9;
    for (int i = 0; i < nexrad_site_count; i++) {
        const nexrad_site_t *s = &nexrad_sites[i];
        double c = sin(lat * r) * sin(s->lat * r) + cos(lat * r) * cos(s->lat * r) * cos((s->lon - lon) * r);
        double d = 6371.0 * acos(c > 1 ? 1 : c < -1 ? -1 : c);
        if (d < best_km) {
            best_km = d;
            best = s;
        }
    }
    if (km) *km = best_km;
    return best;
}

static void fetch(void)
{
    const nexrad_site_t *site = radar_site(NULL);
    if (!site) return;
    char url[96];
    snprintf(url, sizeof(url), "https://radar.weather.gov/ridge/standard/%s_loop.gif", site->id);
    s_state = RADAR_LOADING;
    char *body = NULL;
    size_t len = 0;
    if (!http_get(url, &body, &len)) {
        s_state = RADAR_FAILED;
        return;
    }
    if (len < 6 || memcmp(body, "GIF8", 4) != 0) {
        ESP_LOGW(TAG, "%s: not a GIF", url);
        heap_caps_free(body);
        s_state = RADAR_FAILED;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ready) heap_caps_free(s_ready);   // never shown; replace with the newer one
    s_ready = (uint8_t *)body;
    s_ready_len = len;
    s_ready_at = time(NULL);
    s_ready_site = site->id;
    xSemaphoreGive(s_lock);
    s_last_fetch = time(NULL);
    s_state = RADAR_IDLE;
    ESP_LOGI(TAG, "%s loop: %u KB", site->id, (unsigned)(len / 1024));
}

static void radar_task(void *arg)
{
    for (;;) {
        // Sleep until the page opens or asks for a refresh; while it's open, wake every so often.
        xSemaphoreTake(s_wake, s_active ? pdMS_TO_TICKS(30 * 1000) : portMAX_DELAY);
        if (!s_active || net_state() != NET_CONNECTED || !timesrc_clock_ok()) continue;
        if (s_force || !s_last_fetch || time(NULL) - s_last_fetch >= REFRESH_S) {
            s_force = false;
            fetch();
        }
    }
}

void radar_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_wake = xSemaphoreCreateBinary();
    xTaskCreate(radar_task, "radar", 6144, NULL, 3, NULL);
}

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

bool radar_take(uint8_t **data, size_t *len, time_t *at, const char **site)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool got = s_ready != NULL;
    if (got) {
        *data = s_ready;
        *len = s_ready_len;
        *at = s_ready_at;
        *site = s_ready_site;
        s_ready = NULL;
    }
    xSemaphoreGive(s_lock);
    return got;
}

radar_state_t radar_state(void) { return s_state; }
