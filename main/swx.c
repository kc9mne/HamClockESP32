#include "swx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "sun.h"
#include "timesrc.h"

static const char *TAG = "swx";

#define SWPC "https://services.swpc.noaa.gov/"
#define REFRESH_S      (15 * 60)
#define WIND_REFRESH_S (30 * 60)   // the 1-minute solar-wind files are ~2-3 MB each

static swx_t s_data;
static SemaphoreHandle_t s_lock;
static volatile bool s_active;

static void fill_nan(float *a, int n)
{
    for (int i = 0; i < n; i++) a[i] = NAN;
}

static cJSON *get_json(const char *path)
{
    char url[128], *body;
    size_t len;
    snprintf(url, sizeof(url), SWPC "%s", path);
    if (!http_get(url, &body, &len)) return NULL;
    cJSON *j = cJSON_ParseWithLength(body, len);
    heap_caps_free(body);
    return j;
}

static bool fetch_kp(swx_t *d)
{
    cJSON *j = get_json("products/noaa-planetary-k-index.json");
    if (!cJSON_IsArray(j)) { cJSON_Delete(j); return false; }
    fill_nan(d->kp, SWX_KP_N);
    int n = cJSON_GetArraySize(j);
    for (int i = 0; i < SWX_KP_N && i < n; i++) {
        const cJSON *kp = cJSON_GetObjectItem(cJSON_GetArrayItem(j, n - 1 - i), "Kp");
        if (cJSON_IsNumber(kp)) d->kp[SWX_KP_N - 1 - i] = (float)kp->valuedouble;
    }
    cJSON_Delete(j);
    return true;
}

static bool fetch_sfi(swx_t *d)
{
    // Three readings a day (morning/noon/afternoon); the noon one is the conventional daily value.
    cJSON *j = get_json("json/f107_cm_flux.json");
    if (!cJSON_IsArray(j)) { cJSON_Delete(j); return false; }
    fill_nan(d->sfi, SWX_SFI_N);
    time_t today = time(NULL) / 86400;
    const cJSON *it;
    cJSON_ArrayForEach(it, j) {
        const cJSON *sched = cJSON_GetObjectItem(it, "reporting_schedule");
        const cJSON *flux = cJSON_GetObjectItem(it, "flux");
        const cJSON *tag = cJSON_GetObjectItem(it, "time_tag");
        if (!cJSON_IsString(sched) || strcmp(sched->valuestring, "Noon") || !cJSON_IsNumber(flux) || !cJSON_IsString(tag)) continue;
        long age = (long)(today - utc_parse_iso(tag->valuestring) / 86400);
        if (age >= 0 && age < SWX_SFI_N) d->sfi[SWX_SFI_N - 1 - age] = (float)flux->valuedouble;
    }
    cJSON_Delete(j);
    return true;
}

static bool fetch_xray(swx_t *d)
{
    cJSON *j = get_json("json/goes/primary/xrays-6-hour.json");
    if (!cJSON_IsArray(j)) { cJSON_Delete(j); return false; }
    fill_nan(d->xray_log, SWX_XRAY_N);
    time_t now = time(NULL);
    const cJSON *it;
    cJSON_ArrayForEach(it, j) {
        const cJSON *e = cJSON_GetObjectItem(it, "energy"), *f = cJSON_GetObjectItem(it, "flux");
        const cJSON *tag = cJSON_GetObjectItem(it, "time_tag");
        if (!cJSON_IsString(e) || strcmp(e->valuestring, "0.1-0.8nm") || !cJSON_IsNumber(f) || f->valuedouble <= 0 ||
            !cJSON_IsString(tag)) continue;
        long slot = (long)((now - utc_parse_iso(tag->valuestring)) / 300);   // 5-minute slots back from now
        if (slot < 0 || slot >= SWX_XRAY_N) continue;
        float v = log10f((float)f->valuedouble);
        float *dst = &d->xray_log[SWX_XRAY_N - 1 - slot];
        if (isnan(*dst) || v > *dst) *dst = v;   // keep the peak in each slot so flares show
    }
    cJSON_Delete(j);
    return true;
}

// Finds `"key":` within [p, end) and returns a pointer to its value, or NULL.
static const char *field(const char *p, const char *end, const char *key)
{
    size_t kl = strlen(key);
    for (; p + kl + 3 < end; p++) {
        if (p[0] == '"' && !strncmp(p + 1, key, kl) && p[kl + 1] == '"' && p[kl + 2] == ':') {
            const char *v = p + kl + 3;
            while (v < end && (*v == ' ' || *v == '\t')) v++;   // NOAA writes "key": value
            return v;
        }
    }
    return NULL;
}

// The real-time solar-wind files hold several spacecraft at 1-minute resolution (2-3 MB), too
// big to build a JSON tree for. Scan the text instead, keeping only the active spacecraft, and
// average into 15-minute slots.
static bool scan_rtsw(const char *path, const char *key, float *out, int n)
{
    char url[128], *body;
    size_t len;
    snprintf(url, sizeof(url), SWPC "%s", path);
    if (!http_get(url, &body, &len)) return false;
    float *sum = calloc(n, sizeof(float));
    int *cnt = calloc(n, sizeof(int));
    time_t now = time(NULL);
    const char *p = body;
    int objs = 0;
    while (sum && cnt && (p = strstr(p, "{\"time_tag\"")) != NULL) {
        // ~4000 records in PSRAM take a few seconds to scan; let the idle task (and the
        // watchdog) run now and then.
        if (++objs % 50 == 0) vTaskDelay(2);
        const char *obj_end = strchr(p, '}');
        if (!obj_end) break;
        const char *t = field(p, obj_end, "time_tag"), *a = field(p, obj_end, "active"), *v = field(p, obj_end, key);
        if (t && a && v && !strncmp(a, "true", 4) && strncmp(v, "null", 4)) {
            long slot = (long)((now - utc_parse_iso(t + 1)) / 900);
            if (slot >= 0 && slot < n) {
                sum[n - 1 - slot] += strtof(v, NULL);
                cnt[n - 1 - slot]++;
            }
        }
        p = obj_end;
    }
    for (int i = 0; sum && cnt && i < n; i++) out[i] = cnt[i] ? sum[i] / cnt[i] : NAN;
    free(sum);
    free(cnt);
    heap_caps_free(body);
    return true;
}

static void swx_task(void *arg)
{
    time_t last = 0, last_wind = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) continue;
        time_t now = time(NULL);
        bool do_main = !last || now - last >= REFRESH_S;
        bool do_wind = s_active && (!last_wind || now - last_wind >= WIND_REFRESH_S);
        if (!do_main && !do_wind) continue;

        swx_t d;
        swx_get(&d);
        bool any = false;
        if (do_main) {
            bool ok = fetch_kp(&d) & fetch_sfi(&d) & fetch_xray(&d);
            any = true;
            last = ok ? now : now - REFRESH_S + 120;   // on failure, try again in 2 minutes
        }
        if (do_wind) {
            bool ok = scan_rtsw("json/rtsw/rtsw_wind_1m.json", "proton_speed", d.wind, SWX_WIND_N) &
                      scan_rtsw("json/rtsw/rtsw_mag_1m.json", "bz_gsm", d.bz, SWX_WIND_N);
            any = true;
            last_wind = ok ? now : now - WIND_REFRESH_S + 300;
        }
        if (any) {
            d.updated = now;
            d.generation++;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_data = d;
            xSemaphoreGive(s_lock);
            ESP_LOGI(TAG, "history updated (Kp %.1f, SFI %.0f, X-ray 1e%.1f, wind %.0f, Bz %.1f)",
                     d.kp[SWX_KP_N - 1], d.sfi[SWX_SFI_N - 1], d.xray_log[SWX_XRAY_N - 1],
                     d.wind[SWX_WIND_N - 1], d.bz[SWX_WIND_N - 1]);
        }
    }
}

void swx_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    fill_nan(s_data.kp, SWX_KP_N);
    fill_nan(s_data.sfi, SWX_SFI_N);
    fill_nan(s_data.xray_log, SWX_XRAY_N);
    fill_nan(s_data.wind, SWX_WIND_N);
    fill_nan(s_data.bz, SWX_WIND_N);
    xTaskCreate(swx_task, "swx", 6144, NULL, 1, NULL);   // background work: lowest priority
}

void swx_get(swx_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_data;
    xSemaphoreGive(s_lock);
}

uint32_t swx_generation(void) { return s_data.generation; }

void swx_set_active(bool active) { s_active = active; }
