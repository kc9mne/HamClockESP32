#include "iss.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "timesrc.h"
#include "nvs.h"
#include "sgp4.h"

static const char *TAG = "iss";

#define TLE_URL      "https://celestrak.org/NORAD/elements/gp.php?CATNR=25544&FORMAT=TLE"
#define REFRESH_S    (12 * 3600)   // CelesTrak asks clients not to poll more often than this
#define RETRY_S      (2 * 3600)    // after a failure; CelesTrak blocks (HTTP 403) clients that retry too often
#define NVS_NS       "iss"

static sgp4_sat_t s_sat;
static bool s_ready;
static SemaphoreHandle_t s_lock;

static bool load_tle(const char *l1, const char *l2, const char *source)
{
    sgp4_sat_t sat;
    if (!sgp4_init_tle(&sat, l1, l2)) {
        ESP_LOGW(TAG, "rejected TLE from %s", source);
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_sat = sat;
    s_ready = true;
    xSemaphoreGive(s_lock);
    if (time(NULL) > 1700000000) {
        ESP_LOGI(TAG, "TLE from %s, epoch %.1f h ago", source, (time(NULL) - sat.epoch_unix) / 3600.0);
    } else {
        ESP_LOGI(TAG, "TLE from %s (clock not set yet)", source);
    }
    return true;
}

// Splits "NAME\nLINE1\nLINE2" (any line endings) and returns pointers to the two element lines.
static bool split_tle(char *text, char **l1, char **l2)
{
    *l1 = *l2 = NULL;
    for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (line[0] == '1' && line[1] == ' ') *l1 = line;
        else if (line[0] == '2' && line[1] == ' ') *l2 = line;
    }
    return *l1 && *l2;
}

static bool fetch_tle(void)
{
    char *body, *l1, *l2;
    size_t len;
    if (!http_get(TLE_URL, &body, &len)) {
        return false;
    }
    bool ok = split_tle(body, &l1, &l2) && load_tle(l1, l2, "CelesTrak");
    if (ok) {
        nvs_handle_t h;
        if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_str(h, "l1", l1);
            nvs_set_str(h, "l2", l2);
            nvs_commit(h);
            nvs_close(h);
        }
    }
    heap_caps_free(body);
    return ok;
}

// The earliest time we may ask CelesTrak again, kept in flash so that reboots (or a run of
// reflashing) don't each trigger a download and get the board's address blocked.
static time_t load_next(void)
{
    nvs_handle_t h;
    int64_t v = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i64(h, "next", &v);
        nvs_close(h);
    }
    return (time_t)v;
}

static void save_next(time_t t)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i64(h, "next", (int64_t)t);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void iss_task(void *arg)
{
    for (;;) {
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        time_t now = time(NULL), next = load_next();
        if (now < next && next - now <= REFRESH_S) {
            time_t wait = next - now < 3600 ? next - now : 3600;
            vTaskDelay(pdMS_TO_TICKS(wait * 1000ULL));
            continue;
        }
        bool ok = fetch_tle();
        save_next(time(NULL) + (ok ? REFRESH_S : RETRY_S));
        if (!ok) ESP_LOGW(TAG, "TLE download failed; next try in %d h (using the saved one)", RETRY_S / 3600);
    }
}

void iss_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        char l1[80], l2[80];
        size_t n1 = sizeof(l1), n2 = sizeof(l2);
        if (nvs_get_str(h, "l1", l1, &n1) == ESP_OK && nvs_get_str(h, "l2", l2, &n2) == ESP_OK) {
            load_tle(l1, l2, "flash");
        }
        nvs_close(h);
    }
    xTaskCreate(iss_task, "iss", 6144, NULL, 3, NULL);
}

bool iss_ready(void) { return s_ready; }

// Snapshot the elements so the long pass search doesn't hold the lock.
static bool get_sat(sgp4_sat_t *out)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_ready;
    if (ok) *out = s_sat;
    xSemaphoreGive(s_lock);
    return ok;
}

bool iss_position(double t, double *lat, double *lon, double *alt)
{
    sgp4_sat_t sat;
    return get_sat(&sat) && sgp4_subpoint(&sat, t, lat, lon, alt);
}

bool iss_next_pass(time_t now, double lat, double lon, float min_el, iss_pass_t *out)
{
    sgp4_sat_t sat;
    if (!get_sat(&sat)) {
        return false;
    }
    const int step = 30;   // s; a pass lasts ~10 minutes, so this won't miss one
    double el;
    // If we're already in a pass, back up to its start so the whole pass is reported.
    time_t t = now;
    if (sgp4_elevation(&sat, t, lat, lon, &el) && el > 0) {
        while (t > now - 20 * 60 && sgp4_elevation(&sat, t - step, lat, lon, &el) && el > 0) {
            t -= step;
        }
    }
    bool up = false;
    iss_pass_t p = {0};
    for (; t < now + 24 * 3600; t += step) {
        if (!sgp4_elevation(&sat, t, lat, lon, &el)) {
            return false;
        }
        if (el > 0 && !up) {
            up = true;
            p = (iss_pass_t){.aos = t, .max_el = (float)el, .tmax = t};
        } else if (el > 0 && el > p.max_el) {
            p.max_el = (float)el;
            p.tmax = t;
        } else if (el <= 0 && up) {
            up = false;
            p.los = t;
            if (p.max_el >= min_el) {
                p.in_progress = p.aos <= now && now < p.los;
                *out = p;
                return true;
            }
        }
    }
    return false;
}
