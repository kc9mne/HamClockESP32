#include "solar.h"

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
#include "timesrc.h"
#include "nvs.h"

static const char *TAG = "solar";

#define SWPC "https://services.swpc.noaa.gov/"
#define N0NBH_URL "https://www.hamqsl.com/solarxml.php"

const char *const solar_band_names[SOLAR_BANDS] = {"80m-40m", "30m-20m", "17m-15m", "12m-10m"};
#define REFRESH_S    (10 * 60)
#define RETRY_S      60

static solar_t s_data;
static SemaphoreHandle_t s_lock;

static void save_cache(solar_t *d);

// GETs a JSON document from SWPC and parses it. Caller frees with cJSON_Delete.
static cJSON *fetch_json(const char *path)
{
    char url[160];
    snprintf(url, sizeof(url), SWPC "%s", path);
    char *body;
    size_t len;
    if (!http_get(url, &body, &len)) {
        return NULL;
    }
    cJSON *json = cJSON_ParseWithLength(body, len);
    if (!json) {
        ESP_LOGW(TAG, "%s: JSON parse failed", path);
    }
    heap_caps_free(body);
    return json;
}

// N0NBH's feed: <band name="80m-40m" time="day">Fair</band>, one per band group and time of day.
static bool parse_n0nbh(const char *xml, uint8_t day[SOLAR_BANDS], uint8_t night[SOLAR_BANDS])
{
    int found = 0;
    for (int i = 0; i < SOLAR_BANDS; i++) {
        for (int n = 0; n < 2; n++) {
            char tag[64];
            snprintf(tag, sizeof(tag), "<band name=\"%s\" time=\"%s\">", solar_band_names[i], n ? "night" : "day");
            const char *p = strstr(xml, tag);
            uint8_t v = BAND_UNKNOWN;
            if (p) {
                p += strlen(tag);
                if (strncmp(p, "Good", 4) == 0) v = BAND_GOOD;
                else if (strncmp(p, "Fair", 4) == 0) v = BAND_FAIR;
                else if (strncmp(p, "Poor", 4) == 0) v = BAND_POOR;
            }
            (n ? night : day)[i] = v;
            found += v != BAND_UNKNOWN;
        }
    }
    return found > 0;
}

static bool num(const cJSON *obj, const char *key, double *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(v)) {
        *out = v->valuedouble;
        return true;
    }
    if (cJSON_IsString(v) && v->valuestring[0]) {   // some SWPC feeds quote their numbers
        *out = atof(v->valuestring);
        return true;
    }
    return false;
}

// The summary feeds are one-element arrays; the history feeds are oldest-first arrays.
static const cJSON *last_item(const cJSON *arr)
{
    int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    return n ? cJSON_GetArrayItem(arr, n - 1) : NULL;
}

static void fetch_all(void)
{
    solar_t d;
    solar_get(&d);
    bool any = false, got_sfi = false, got_kp = false;
    double v, v2;
    cJSON *j;
    time_t now = time(NULL);

    if ((j = fetch_json("products/summary/10cm-flux.json"))) {
        if (num(last_item(j), "flux", &v)) {
            d.sfi = (int)(v + 0.5);
            d.have_sfi = any = got_sfi = true;
            d.sfi_at = now;
        }
        cJSON_Delete(j);
    }
    if ((j = fetch_json("products/noaa-planetary-k-index.json"))) {
        const cJSON *k = last_item(j);
        if (num(k, "Kp", &v) && num(k, "a_running", &v2)) {
            d.kp = (float)v;
            d.a = (int)v2;
            d.have_kp = any = got_kp = true;
            d.kp_at = now;
        }
        cJSON_Delete(j);
    }
    if ((j = fetch_json("products/summary/solar-wind-speed.json"))) {
        if (num(last_item(j), "proton_speed", &v)) {
            d.wind_kms = (int)v;
            d.have_wind = any = true;
        }
        cJSON_Delete(j);
    }
    if ((j = fetch_json("products/summary/solar-wind-mag-field.json"))) {
        const cJSON *m = last_item(j);
        if (num(m, "bt", &v) && num(m, "bz_gsm", &v2)) {
            d.bt = (int)v;
            d.bz = (int)v2;
            d.have_mag = any = true;
        }
        cJSON_Delete(j);
    }
    if ((j = fetch_json("json/goes/primary/xrays-6-hour.json"))) {
        // Newest long-channel (0.1-0.8 nm) sample; the array interleaves both channels.
        for (int i = cJSON_GetArraySize(j) - 1; i >= 0; i--) {
            const cJSON *e = cJSON_GetArrayItem(j, i);
            const cJSON *energy = cJSON_GetObjectItemCaseSensitive(e, "energy");
            if (cJSON_IsString(energy) && strcmp(energy->valuestring, "0.1-0.8nm") == 0 && num(e, "flux", &v)) {
                d.xray = v;
                d.have_xray = any = true;
                break;
            }
        }
        cJSON_Delete(j);
    }

    char *xml;
    size_t xml_len;
    if (http_get(N0NBH_URL, &xml, &xml_len)) {
        if (parse_n0nbh(xml, d.band_day, d.band_night)) {
            d.have_bands = any = true;
            d.bands_at = now;
        } else {
            ESP_LOGW(TAG, "N0NBH: no band conditions in response");
        }
        heap_caps_free(xml);
    }

    if (got_sfi || got_kp) {
        save_cache(&d);
    }
    if (any) {
        d.updated = now;
        d.generation++;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_data = d;
        xSemaphoreGive(s_lock);
        char xr[8] = "--";
        if (d.have_xray) {
            solar_xray_class(d.xray, xr, sizeof(xr));
        }
        ESP_LOGI(TAG, "SFI %d  Kp %.2f  A %d  X-ray %s  wind %d km/s  Bt %d Bz %d",
                 d.sfi, d.kp, d.a, xr, d.wind_kms, d.bt, d.bz);
        static const char rating[] = "?PFG";
        ESP_LOGI(TAG, "bands day/night: 80-40 %c/%c  30-20 %c/%c  17-15 %c/%c  12-10 %c/%c",
                 rating[d.band_day[0]], rating[d.band_night[0]], rating[d.band_day[1]], rating[d.band_night[1]],
                 rating[d.band_day[2]], rating[d.band_night[2]], rating[d.band_day[3]], rating[d.band_night[3]]);
    }
}

// Persist the latest SFI/Kp so the band estimate still has something to work from after a
// reboot without internet. Only written when a value changes, to spare the flash.
#define NVS_NS "solar"

static void save_cache(solar_t *d)
{
    int sfi = d->have_sfi ? d->sfi : d->cached_sfi;
    float kp = d->have_kp ? d->kp : d->cached_kp;
    if (d->have_cached && sfi == d->cached_sfi && kp == d->cached_kp) {
        return;
    }
    d->have_cached = true;
    d->cached_sfi = sfi;
    d->cached_kp = kp;
    d->cached_at = time(NULL);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "sfi", sfi);
    nvs_set_i32(h, "kp100", (int32_t)(kp * 100.0f + 0.5f));
    nvs_set_i64(h, "at", (int64_t)d->cached_at);
    nvs_commit(h);
    nvs_close(h);
}

static void load_cache(solar_t *d)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t sfi, kp100;
    int64_t at;
    if (nvs_get_i32(h, "sfi", &sfi) == ESP_OK && nvs_get_i32(h, "kp100", &kp100) == ESP_OK &&
        nvs_get_i64(h, "at", &at) == ESP_OK) {
        d->have_cached = true;
        d->cached_sfi = sfi;
        d->cached_kp = kp100 / 100.0f;
        d->cached_at = (time_t)at;
        ESP_LOGI(TAG, "cached SFI %ld Kp %.2f from flash", (long)sfi, d->cached_kp);
    }
    nvs_close(h);
}

// Simple rules of thumb, tuned to agree with N0NBH's table at moderate activity:
// higher flux opens the higher bands, the low bands are better at night, and geomagnetic
// activity (Kp) knocks everything down a step or two.
void solar_estimate_bands(int sfi, float kp, uint8_t day[SOLAR_BANDS], uint8_t night[SOLAR_BANDS])
{
    // Flux thresholds for {Fair, Good} on each band group.
    static const int day_th[SOLAR_BANDS][2] = {{0, 9999}, {70, 90}, {90, 120}, {110, 150}};
    static const int night_th[SOLAR_BANDS][2] = {{0, 0}, {70, 90}, {90, 180}, {150, 9999}};
    int penalty = kp >= 6 ? 2 : kp >= 4 ? 1 : 0;
    for (int i = 0; i < SOLAR_BANDS; i++) {
        int d = sfi >= day_th[i][1] ? BAND_GOOD : sfi >= day_th[i][0] ? BAND_FAIR : BAND_POOR;
        int n = sfi >= night_th[i][1] ? BAND_GOOD : sfi >= night_th[i][0] ? BAND_FAIR : BAND_POOR;
        d -= penalty;
        n -= penalty;
        day[i] = d < BAND_POOR ? BAND_POOR : d;
        night[i] = n < BAND_POOR ? BAND_POOR : n;
    }
}

static void solar_task(void *arg)
{
    for (;;) {
        // TLS certificate checks need a correct clock, so wait for NTP first.
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        fetch_all();
        solar_t d;
        solar_get(&d);
        bool ok = d.updated && time(NULL) - d.updated < 5;
        vTaskDelay(pdMS_TO_TICKS((ok ? REFRESH_S : RETRY_S) * 1000));
    }
}

void solar_start(void)
{
    load_cache(&s_data);
    s_lock = xSemaphoreCreateMutex();
    // TLS handshakes need a deep stack.
    xTaskCreate(solar_task, "solar", 8192, NULL, 4, NULL);
}

void solar_get(solar_t *out)
{
    if (!s_lock) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_data;
    xSemaphoreGive(s_lock);
}

void solar_xray_class(double flux, char *buf, int len)
{
    static const char cls[] = "ABCMX";
    double base = 1e-8;
    int i = 0;
    while (i < 4 && flux >= base * 10) {
        base *= 10;
        i++;
    }
    snprintf(buf, len, "%c%.1f", cls[i], flux / base);
}
