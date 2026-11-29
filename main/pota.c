#include "pota.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "psk.h"
#include "timesrc.h"

static const char *TAG = "pota";

#define POTA_URL  "https://api.pota.app/spot/activator"
#define REFRESH_S 120
#define RETRY_S   60

static pota_spot_t *s_spots;
static int s_count;
static uint32_t s_gen;
static time_t s_updated;
static SemaphoreHandle_t s_lock;

static uint8_t band_for(uint32_t khz)
{
    static const struct { uint32_t lo, hi; uint8_t band; } bands[] = {
        {1800, 2000, PSK_BAND_160}, {3500, 4000, PSK_BAND_80}, {5250, 5450, PSK_BAND_60},
        {7000, 7300, PSK_BAND_40}, {10100, 10150, PSK_BAND_30}, {14000, 14350, PSK_BAND_20},
        {18068, 18168, PSK_BAND_17}, {21000, 21450, PSK_BAND_15}, {24890, 24990, PSK_BAND_12},
        {28000, 29700, PSK_BAND_10}, {50000, 54000, PSK_BAND_6},
    };
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
        if (khz >= bands[i].lo && khz <= bands[i].hi) return bands[i].band;
    }
    return PSK_BAND_OTHER;
}

// "2026-11-29T20:39:16" (UTC) -> time_t
static time_t parse_utc(const char *s)
{
    int Y, M, D, h, m, sec;
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return 0;
    int y = Y - (M <= 2);
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
    long days = era * 146097L + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468L;
    return (time_t)days * 86400 + h * 3600 + m * 60 + sec;
}

static const char *str(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static int cmp_newest(const void *a, const void *b)
{
    time_t ta = ((const pota_spot_t *)a)->spot_time, tb = ((const pota_spot_t *)b)->spot_time;
    return ta < tb ? 1 : ta > tb ? -1 : 0;
}

static bool fetch(void)
{
    char *body;
    size_t len;
    if (!http_get(POTA_URL, &body, &len)) return false;
    cJSON *arr = cJSON_ParseWithLength(body, len);
    heap_caps_free(body);
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(arr);
        return false;
    }

    static pota_spot_t tmp[POTA_MAX_SPOTS];
    int n = 0, qrt = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (n >= POTA_MAX_SPOTS) break;
        const cJSON *lat = cJSON_GetObjectItem(it, "latitude"), *lon = cJSON_GetObjectItem(it, "longitude");
        if (!cJSON_IsNumber(lat) || !cJSON_IsNumber(lon)) continue;
        // Activators post "QRT" when they've finished; no point chasing them.
        if (!strncasecmp(str(it, "comments"), "QRT", 3)) {
            qrt++;
            continue;
        }
        pota_spot_t *p = &tmp[n];
        memset(p, 0, sizeof(*p));
        p->lat = (float)lat->valuedouble;
        p->lon = (float)lon->valuedouble;
        p->freq_khz = (uint32_t)atof(str(it, "frequency"));
        p->band = band_for(p->freq_khz);
        p->spot_time = parse_utc(str(it, "spotTime"));
        strlcpy(p->call, str(it, "activator"), sizeof(p->call));
        strlcpy(p->mode, str(it, "mode"), sizeof(p->mode));
        strlcpy(p->park, str(it, "reference"), sizeof(p->park));
        if (p->call[0]) n++;
    }
    cJSON_Delete(arr);
    qsort(tmp, n, sizeof(tmp[0]), cmp_newest);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_spots, tmp, n * sizeof(tmp[0]));
    s_count = n;
    s_updated = time(NULL);
    s_gen++;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%d activators on the air (%d QRT skipped)%s%s", n, qrt, n ? "; newest " : "", n ? tmp[0].call : "");
    return true;
}

static void pota_task(void *arg)
{
    for (;;) {
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        bool ok = fetch();
        vTaskDelay(pdMS_TO_TICKS((ok ? REFRESH_S : RETRY_S) * 1000));
    }
}

void pota_start(void)
{
    s_spots = heap_caps_calloc(POTA_MAX_SPOTS, sizeof(pota_spot_t), MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    if (!s_spots || !s_lock) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    xTaskCreate(pota_task, "pota", 6144, NULL, 3, NULL);
}

int pota_get_spots(pota_spot_t *out, int max)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_count < max ? s_count : max;
    memcpy(out, s_spots, n * sizeof(pota_spot_t));
    xSemaphoreGive(s_lock);
    return n;
}

uint32_t pota_generation(void) { return s_gen; }
time_t pota_updated(void) { return s_updated; }
