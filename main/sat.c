#include "sat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "nvs.h"
#include "sgp4.h"
#include "station.h"
#include "timesrc.h"

static const char *TAG = "sat";

// AMSAT's bare TLEs: no request limits, amateur nicknames (AO-91, SO-50...). CelesTrak blocks
// clients that fetch too often, which a frequently rebooted clock easily does.
#define TLE_URL      "https://www.amsat.org/tle/current/nasabare.txt"
#define REFRESH_S    (12 * 3600)
#define RETRY_S      (2 * 3600)
#define PASS_EVERY_S (10 * 60)
#define NVS_NS       "sat"

typedef struct {
    char name[24];
    int norad;
    sgp4_sat_t el;
    bool have_pass;
    sat_pass_t pass;
} sat_t;

static sat_t *s_sats;
static int s_count;
static int s_sel[SAT_MAX_SEL], s_nsel;   // NORAD ids, so the choice survives a new element set
static int s_feat = SAT_ISS_NORAD;
static volatile uint32_t s_gen;
static volatile bool s_recompute;
static SemaphoreHandle_t s_lock;

// ---------- selection, saved in flash ----------

static void save_selection(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "sel", s_sel, s_nsel * sizeof(int));
    nvs_set_i32(h, "feat", s_feat);
    nvs_commit(h);
    nvs_close(h);
}

static void load_selection(void)
{
    nvs_handle_t h;
    s_nsel = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_sel);
        if (nvs_get_blob(h, "sel", s_sel, &len) == ESP_OK) s_nsel = len / sizeof(int);
        int32_t f;
        if (nvs_get_i32(h, "feat", &f) == ESP_OK) s_feat = f;
        nvs_close(h);
    }
    if (!s_nsel) {   // first run: the ISS
        s_sel[0] = SAT_ISS_NORAD;
        s_nsel = 1;
    }
}

static bool is_selected(int norad)
{
    for (int i = 0; i < s_nsel; i++) if (s_sel[i] == norad) return true;
    return false;
}

// ---------- elements ----------

// Parses "NAME\nLINE1\nLINE2\n..." into a fresh array. Deep-space objects (SGP4 can't do them
// here, e.g. QO-100) are skipped.
static int parse(char *text, sat_t *out, int max)
{
    int n = 0;
    char *name = NULL, *l1 = NULL;
    for (char *line = strtok(text, "\r\n"); line && n < max; line = strtok(NULL, "\r\n")) {
        if (line[0] == '1' && line[1] == ' ') {
            l1 = line;
        } else if (line[0] == '2' && line[1] == ' ' && l1) {
            sat_t *s = &out[n];
            memset(s, 0, sizeof(*s));
            if (sgp4_init_tle(&s->el, l1, line)) {
                strlcpy(s->name, name ? name : "?", sizeof(s->name));
                for (int k = strlen(s->name) - 1; k >= 0 && s->name[k] == ' '; k--) s->name[k] = '\0';
                s->norad = atoi(l1 + 2);
                n++;
            }
            l1 = NULL;
            name = NULL;
        } else {
            name = line;
        }
    }
    return n;
}

static bool install(char *text, const char *source)
{
    sat_t *tmp = heap_caps_calloc(SAT_MAX, sizeof(sat_t), MALLOC_CAP_SPIRAM);
    if (!tmp) return false;
    int n = parse(text, tmp, SAT_MAX);
    if (n < 5) {   // clearly not the file we wanted
        heap_caps_free(tmp);
        ESP_LOGW(TAG, "only %d satellites in data from %s; ignored", n, source);
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_sats, tmp, n * sizeof(sat_t));
    s_count = n;
    s_gen++;
    xSemaphoreGive(s_lock);
    heap_caps_free(tmp);
    s_recompute = true;
    ESP_LOGI(TAG, "%d satellites from %s", n, source);
    return true;
}

static bool fetch(void)
{
    char *body;
    size_t len;
    if (!http_get(TLE_URL, &body, &len)) return false;
    // Keep a copy in flash before parse() chops the text up.
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "tle", body, len + 1) != ESP_OK) ESP_LOGW(TAG, "couldn't cache elements in flash");
        nvs_commit(h);
        nvs_close(h);
    }
    bool ok = install(body, "AMSAT");
    heap_caps_free(body);
    return ok;
}

static void load_cached(void)
{
    nvs_handle_t h;
    size_t len = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "tle", NULL, &len) == ESP_OK && len > 0) {
        char *buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
        if (buf && nvs_get_blob(h, "tle", buf, &len) == ESP_OK) install(buf, "flash");
        heap_caps_free(buf);
    }
    nvs_close(h);
}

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

// ---------- passes ----------

static bool next_pass(const sgp4_sat_t *el, time_t now, double lat, double lon, sat_pass_t *out)
{
    const int step = 30;   // s; passes last several minutes, so this won't miss one
    double e;
    time_t t = now;
    // Already in a pass: back up to its start so the whole pass is reported.
    if (sgp4_elevation(el, t, lat, lon, &e) && e > 0) {
        while (t > now - 20 * 60 && sgp4_elevation(el, t - step, lat, lon, &e) && e > 0) t -= step;
    }
    bool up = false;
    sat_pass_t p = {0};
    for (; t < now + 24 * 3600; t += step) {
        if (!sgp4_elevation(el, t, lat, lon, &e)) return false;
        if (e > 0 && !up) {
            up = true;
            p = (sat_pass_t){.aos = t, .max_el = (float)e, .tmax = t};
        } else if (e > 0 && e > p.max_el) {
            p.max_el = (float)e;
            p.tmax = t;
        } else if (e <= 0 && up) {
            up = false;
            p.los = t;
            if (p.max_el >= SAT_MIN_EL) {
                *out = p;
                return true;
            }
        }
    }
    return false;
}

static void compute_passes(void)
{
    double lat, lon;
    if (!station_latlon(&lat, &lon)) return;
    time_t now = time(NULL);
    int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_count;
    xSemaphoreGive(s_lock);
    for (int i = 0; i < n; i++) {
        sgp4_sat_t el;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (i >= s_count) {
            xSemaphoreGive(s_lock);
            break;
        }
        el = s_sats[i].el;
        xSemaphoreGive(s_lock);
        sat_pass_t p;
        bool ok = next_pass(&el, now, lat, lon, &p);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (i < s_count) {
            s_sats[i].have_pass = ok;
            if (ok) s_sats[i].pass = p;
        }
        xSemaphoreGive(s_lock);
        vTaskDelay(1);   // let everything else breathe between satellites
    }
    s_gen++;
    ESP_LOGI(TAG, "passes for %d satellites in %lld ms", n, (esp_timer_get_time() - t0) / 1000);
}

static void sat_task(void *arg)
{
    load_cached();
    time_t last_pass = 0;
    uint32_t station_gen = station_generation();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        bool clock_ok = time(NULL) > 1700000000;
        time_t now = time(NULL);

        if (net_state() == NET_CONNECTED && timesrc_clock_ok()) {
            time_t next = load_next();
            // Download when due; also if the stored "next" is implausibly far ahead (clock was wrong).
            if (now >= next || next - now > REFRESH_S) {
                bool ok = fetch();
                save_next(time(NULL) + (ok ? REFRESH_S : RETRY_S));
                if (!ok) ESP_LOGW(TAG, "element download failed; next try in %d h", RETRY_S / 3600);
            }
        }
        if (station_generation() != station_gen) {
            station_gen = station_generation();
            s_recompute = true;
        }
        // Also as soon as a satellite's pass is over, so its next one replaces it.
        if (clock_ok && s_count && !s_recompute && now - last_pass >= 60) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            for (int i = 0; i < s_count; i++) {
                if (s_sats[i].have_pass && s_sats[i].pass.los < now) s_recompute = true;
            }
            xSemaphoreGive(s_lock);
        }
        if (clock_ok && s_count && (s_recompute || now - last_pass >= PASS_EVERY_S)) {
            s_recompute = false;
            compute_passes();
            last_pass = now;
        }
    }
}

void sat_start(void)
{
    s_sats = heap_caps_calloc(SAT_MAX, sizeof(sat_t), MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    load_selection();
    if (s_sats && s_lock) xTaskCreate(sat_task, "sat", 8192, NULL, 2, NULL);
}

// ---------- queries ----------

int sat_count(void) { return s_count; }
uint32_t sat_generation(void) { return s_gen; }
void sat_recompute(void) { s_recompute = true; }

bool sat_info(int idx, sat_info_t *out)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = idx >= 0 && idx < s_count;
    if (ok) {
        const sat_t *s = &s_sats[idx];
        strlcpy(out->name, s->name, sizeof(out->name));
        out->norad = s->norad;
        out->selected = is_selected(s->norad);
        out->featured = s->norad == s_feat;
        out->have_pass = s->have_pass;
        out->pass = s->pass;
    }
    xSemaphoreGive(s_lock);
    return ok;
}

bool sat_position(int idx, double t, double *lat, double *lon, double *alt)
{
    if (!s_lock) return false;
    sgp4_sat_t el;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = idx >= 0 && idx < s_count;
    if (ok) el = s_sats[idx].el;
    xSemaphoreGive(s_lock);
    return ok && sgp4_subpoint(&el, t, lat, lon, alt);
}

int sat_featured(void)
{
    if (!s_lock) return -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int found = -1;
    for (int i = 0; i < s_count; i++) {
        if (s_sats[i].norad == s_feat) {
            found = i;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    return found;
}

void sat_set_selected(int idx, bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (idx < 0 || idx >= s_count) {
        xSemaphoreGive(s_lock);
        return;
    }
    int norad = s_sats[idx].norad;
    if (on && !is_selected(norad) && s_nsel < SAT_MAX_SEL) {
        s_sel[s_nsel++] = norad;
    } else if (!on) {
        int w = 0;
        for (int i = 0; i < s_nsel; i++) if (s_sel[i] != norad) s_sel[w++] = s_sel[i];
        s_nsel = w;
    }
    s_gen++;
    xSemaphoreGive(s_lock);
    save_selection();
}

void sat_set_featured(int idx)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (idx >= 0 && idx < s_count) {
        s_feat = s_sats[idx].norad;
        if (!is_selected(s_feat) && s_nsel < SAT_MAX_SEL) s_sel[s_nsel++] = s_feat;   // featured is always shown
        s_gen++;
    }
    xSemaphoreGive(s_lock);
    save_selection();
}
