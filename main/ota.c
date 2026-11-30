#include "ota.h"

#include <stdio.h>
#include <string.h>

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

static const char *TAG = "ota";

const char *const ota_prog_names[OTA_PROGS] = {"POTA", "SOTA", "WWFF", "IOTA", "BOTA"};
const uint32_t ota_prog_colours[OTA_PROGS] = {0x4CC26A, 0xE0913A, 0x3CC8C0, 0x4C9BEA, 0xB78CE8};
// Spothole's names for them, in the same order.
static const char *const s_activity[OTA_PROGS] = {"POTA", "SOTA", "WWFF", "IOTA", "WWBOTA"};

#define BASE "https://spothole.app/api/v3/"
#define ACTS "activity=POTA,SOTA,WWFF,IOTA,WWBOTA"
// Last hour, one spot per activator; only the fields we use, to keep it to a few KB.
#define SPOTS_URL  BASE "spots?" ACTS "&max_age=3600&dedupe=true&limit=120&fields=dx_call,freq,mode,time,qrt,activity_refs"
// Upcoming activations, skipping the "all year" POTA alerts some people post.
#define ALERTS_URL BASE "alerts?" ACTS "&max_duration=86400&limit=150&fields=dx_calls,freqs_modes,start_time,end_time,comment,activity_refs"

#define SPOTS_REFRESH_S  120   // Spothole itself polls POTA every two minutes
#define ALERTS_REFRESH_S (15 * 60)
#define RETRY_S          60

typedef struct {
    ota_item_t *items;
    int count, max;
    time_t updated, tried;
    bool failed;
} list_t;

static list_t s_list[2];   // [0] spots, [1] alerts
static uint32_t s_gen;
static SemaphoreHandle_t s_lock, s_wake;
static volatile bool s_active;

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

// Copies UTF-8 text as plain ASCII (the display fonts have nothing else): accented Latin letters
// lose their accents, anything else is dropped, and runs of whitespace become one space.
static void ascii(char *dst, size_t n, const char *s)
{
    // U+00C0..U+00FF without accents
    static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    size_t o = 0;
    bool space = true;   // also trims leading spaces
    while (s && *s && o + 1 < n) {
        unsigned char c = (unsigned char)*s;
        char out = 0;
        if (c < 0x80) {
            out = (c == '\t' || c == '\n' || c == '\r') ? ' ' : (char)c;
            s++;
        } else {
            int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            if (len == 2 && s[1]) {
                unsigned cp = (c & 0x1F) << 6 | ((unsigned char)s[1] & 0x3F);
                if (cp >= 0xC0 && cp <= 0xFF) out = latin1[cp - 0xC0];
            }
            for (int i = 0; i < len && *s; i++) s++;
        }
        if (!out || (out == ' ' && space)) continue;
        space = out == ' ';
        dst[o++] = out;
    }
    while (o && dst[o - 1] == ' ') o--;
    dst[o] = 0;
}

static const char *str(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static double num(const cJSON *o, const char *k, bool *ok)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (ok) *ok = cJSON_IsNumber(v);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

// Fills in the program, reference and location from "activity_refs": the first reference in one
// of our programs is the one shown. False if it has none of them.
static bool refs(const cJSON *it, ota_item_t *p)
{
    const cJSON *ref;
    cJSON_ArrayForEach(ref, cJSON_GetObjectItemCaseSensitive(it, "activity_refs")) {
        const char *act = str(ref, "activity");
        for (int k = 0; k < OTA_PROGS; k++) {
            if (strcmp(act, s_activity[k]) != 0) continue;
            if (!p->progs) {
                p->prog = k;
                ascii(p->ref, sizeof(p->ref), str(ref, "id"));
                ascii(p->name, sizeof(p->name), str(ref, "name"));
                bool la, lo;
                p->lat = num(ref, "latitude", &la);
                p->lon = num(ref, "longitude", &lo);
                p->has_loc = la && lo;
            }
            p->progs |= 1 << k;
        }
    }
    return p->progs != 0;
}

static int parse_spots(cJSON *arr, ota_item_t *out, int max)
{
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (n >= max) break;
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "qrt"))) continue;
        ota_item_t *p = &out[n];
        memset(p, 0, sizeof(*p));
        if (!refs(it, p)) continue;
        ascii(p->call, sizeof(p->call), str(it, "dx_call"));
        ascii(p->mode, sizeof(p->mode), str(it, "mode"));
        p->freq_khz = (uint32_t)(num(it, "freq", NULL) / 1000.0 + 0.5);
        p->band = band_for(p->freq_khz);
        p->t = (time_t)num(it, "time", NULL);
        if (p->call[0]) n++;
    }
    // Spothole sends newest first already, but don't depend on it.
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && out[j].t > out[j - 1].t; j--) {
            ota_item_t tmp = out[j];
            out[j] = out[j - 1];
            out[j - 1] = tmp;
        }
    }
    return n;
}

static int parse_alerts(cJSON *arr, ota_item_t *out, int max)
{
    int n = 0;
    time_t now = time(NULL);
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (n >= max) break;
        ota_item_t *p = &out[n];
        memset(p, 0, sizeof(*p));
        if (!refs(it, p)) continue;
        const cJSON *calls = cJSON_GetObjectItemCaseSensitive(it, "dx_calls");
        const cJSON *first = cJSON_GetArrayItem(calls, 0);
        if (cJSON_IsString(first)) ascii(p->call, sizeof(p->call), first->valuestring);
        p->t = (time_t)num(it, "start_time", NULL);
        p->end = (time_t)num(it, "end_time", NULL);
        // Already over (or started over 3 hours ago with no end given): gone.
        if (p->end ? p->end < now : p->t < now - 3 * 3600) continue;
        char fm[48], cm[48];
        ascii(fm, sizeof(fm), str(it, "freqs_modes"));
        ascii(cm, sizeof(cm), str(it, "comment"));
        char both[sizeof(fm) + 2 + sizeof(cm)];
        snprintf(both, sizeof(both), "%s%s%s", fm, fm[0] && cm[0] ? "  " : "", cm);
        strlcpy(p->extra, both, sizeof(p->extra));
        if (p->call[0] && p->t) n++;
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && out[j].t < out[j - 1].t; j--) {
            ota_item_t tmp = out[j];
            out[j] = out[j - 1];
            out[j - 1] = tmp;
        }
    }
    return n;
}

static void fetch(int which)
{
    list_t *l = &s_list[which];
    l->tried = time(NULL);
    char *body;
    size_t len;
    cJSON *arr = NULL;
    if (http_get(which ? ALERTS_URL : SPOTS_URL, &body, &len)) {
        arr = cJSON_ParseWithLength(body, len);
        heap_caps_free(body);
    }
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(arr);
        l->failed = true;
        s_gen++;
        ESP_LOGW(TAG, "%s: fetch failed", which ? "alerts" : "spots");
        return;
    }
    ota_item_t *tmp = heap_caps_malloc(l->max * sizeof(ota_item_t), MALLOC_CAP_SPIRAM);
    if (!tmp) {
        cJSON_Delete(arr);
        return;
    }
    int n = which ? parse_alerts(arr, tmp, l->max) : parse_spots(arr, tmp, l->max);
    cJSON_Delete(arr);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(l->items, tmp, n * sizeof(ota_item_t));
    l->count = n;
    l->updated = time(NULL);
    l->failed = false;
    s_gen++;
    xSemaphoreGive(s_lock);
    heap_caps_free(tmp);
    ESP_LOGI(TAG, "%d %s", n, which ? "upcoming activations" : "activators on the air");
}

static void ota_task(void *arg)
{
    for (;;) {
        xSemaphoreTake(s_wake, pdMS_TO_TICKS(10 * 1000));
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) continue;
        time_t now = time(NULL);
        for (int w = 0; w < 2; w++) {
            const list_t *l = &s_list[w];
            int every = l->failed ? RETRY_S : w ? ALERTS_REFRESH_S : SPOTS_REFRESH_S;
            // Once after start-up so the page has something straight away; then only while it's open.
            if (!l->tried || (s_active && now - l->tried >= every)) fetch(w);
        }
    }
}

void ota_start(void)
{
    for (int w = 0; w < 2; w++) {
        s_list[w].max = w ? OTA_MAX_ALERTS : OTA_MAX_SPOTS;
        s_list[w].items = heap_caps_calloc(s_list[w].max, sizeof(ota_item_t), MALLOC_CAP_SPIRAM);
    }
    s_lock = xSemaphoreCreateMutex();
    s_wake = xSemaphoreCreateBinary();
    if (!s_list[0].items || !s_list[1].items || !s_lock || !s_wake) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    xTaskCreate(ota_task, "ota", 6144, NULL, 3, NULL);
}

void ota_set_active(bool active)
{
    s_active = active;
    if (active && s_wake) xSemaphoreGive(s_wake);
}

int ota_get(bool alerts, ota_item_t *out, int max)
{
    if (!s_lock) return 0;
    const list_t *l = &s_list[alerts ? 1 : 0];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = l->count < max ? l->count : max;
    memcpy(out, l->items, n * sizeof(ota_item_t));
    xSemaphoreGive(s_lock);
    return n;
}

uint32_t ota_generation(void) { return s_gen; }
time_t ota_updated(bool alerts) { return s_list[alerts ? 1 : 0].updated; }
bool ota_failed(bool alerts) { return s_list[alerts ? 1 : 0].failed; }
