#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "settings";

const settings_tz_t settings_zones[] = {
    {"UTC", "UTC0"},
    {"Hawaii", "HST10"},
    {"Alaska", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"Pacific (US/Can)", "PST8PDT,M3.2.0,M11.1.0"},
    {"Mountain (US/Can)", "MST7MDT,M3.2.0,M11.1.0"},
    {"Arizona", "MST7"},
    {"Central (US/Can)", "CST6CDT,M3.2.0,M11.1.0"},
    {"Mexico City", "CST6"},
    {"Eastern (US/Can)", "EST5EDT,M3.2.0,M11.1.0"},
    {"Atlantic (Canada)", "AST4ADT,M3.2.0,M11.1.0"},
    {"Puerto Rico", "AST4"},
    {"Newfoundland", "NST3:30NDT,M3.2.0,M11.1.0"},
    {"Brazil / Argentina", "<-03>3"},
    {"UK / Ireland", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Eastern Europe", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"South Africa", "SAST-2"},
    {"Moscow", "MSK-3"},
    {"Gulf (UAE)", "<+04>-4"},
    {"India", "IST-5:30"},
    {"Thailand", "<+07>-7"},
    {"China / Singapore / Perth", "<+08>-8"},
    {"Japan / Korea", "JST-9"},
    {"Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3"},
    {"Brisbane", "AEST-10"},
    {"Sydney / Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"New Zealand", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};
const int settings_zone_count = sizeof(settings_zones) / sizeof(settings_zones[0]);

#define NS "cfg"

static int s_tz;
static bool s_12h, s_miles, s_dim;
static uint8_t s_bright = BACKLIGHT_PERCENT, s_dim_bright = 15;
static uint32_t s_gen;

static int find_zone(const char *posix)
{
    for (int i = 0; i < settings_zone_count; i++) {
        if (strcmp(settings_zones[i].posix, posix) == 0) return i;
    }
    return -1;
}

static void apply_tz(void)
{
    setenv("TZ", settings_zones[s_tz].posix, 1);
    tzset();
}

static void put_u8(const char *key, uint8_t v)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, key, v);
    nvs_commit(h);
    nvs_close(h);
}

void settings_load(void)
{
    int def = find_zone(LOCAL_TZ);
    s_tz = def >= 0 ? def : 0;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        // The zone is saved by its POSIX rule rather than its place in the list, so the list
        // can change without moving anyone's clock.
        char tz[48];
        size_t len = sizeof(tz);
        if (nvs_get_str(h, "tz", tz, &len) == ESP_OK) {
            int i = find_zone(tz);
            if (i >= 0) s_tz = i;
        }
        uint8_t v;
        if (nvs_get_u8(h, "h12", &v) == ESP_OK) s_12h = v;
        if (nvs_get_u8(h, "mi", &v) == ESP_OK) s_miles = v;
        if (nvs_get_u8(h, "bri", &v) == ESP_OK && v >= 5 && v <= 100) s_bright = v;
        if (nvs_get_u8(h, "dim", &v) == ESP_OK) s_dim = v;
        if (nvs_get_u8(h, "dimb", &v) == ESP_OK && v >= 1 && v <= 100) s_dim_bright = v;
        nvs_close(h);
    }
    apply_tz();
    ESP_LOGI(TAG, "zone %s, %s, %s, brightness %u%%%s", settings_zones[s_tz].name, s_12h ? "12h" : "24h",
             s_miles ? "miles" : "km", s_bright, s_dim ? ", dims at night" : "");
}

int settings_tz(void) { return s_tz; }

void settings_set_tz(int idx)
{
    if (idx < 0 || idx >= settings_zone_count || idx == s_tz) return;
    s_tz = idx;
    apply_tz();
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "tz", settings_zones[idx].posix);
        nvs_commit(h);
        nvs_close(h);
    }
    s_gen++;
}

bool settings_12h(void) { return s_12h; }
void settings_set_12h(bool on)
{
    s_12h = on;
    put_u8("h12", on);
    s_gen++;
}

bool settings_miles(void) { return s_miles; }
void settings_set_miles(bool on)
{
    s_miles = on;
    put_u8("mi", on);
    s_gen++;
}

uint8_t settings_brightness(void) { return s_bright; }
void settings_set_brightness(uint8_t pct)
{
    s_bright = pct < 5 ? 5 : pct > 100 ? 100 : pct;
    put_u8("bri", s_bright);
    s_gen++;
}

bool settings_dim(void) { return s_dim; }
void settings_set_dim(bool on)
{
    s_dim = on;
    put_u8("dim", on);
    s_gen++;
}

uint8_t settings_dim_brightness(void) { return s_dim_bright; }
void settings_set_dim_brightness(uint8_t pct)
{
    s_dim_bright = pct < 1 ? 1 : pct > 100 ? 100 : pct;
    put_u8("dimb", s_dim_bright);
    s_gen++;
}

uint32_t settings_generation(void) { return s_gen; }

int settings_dist(double km) { return (int)((s_miles ? km / 1.609344 : km) + 0.5); }
const char *settings_dist_unit(void) { return s_miles ? "mi" : "km"; }

void settings_fmt_hm(char *buf, size_t n, time_t t)
{
    struct tm l;
    localtime_r(&t, &l);
    if (s_12h) {
        int h = l.tm_hour % 12;
        snprintf(buf, n, "%d:%02d%c", h ? h : 12, l.tm_min, l.tm_hour < 12 ? 'a' : 'p');
    } else {
        snprintf(buf, n, "%02d:%02d", l.tm_hour, l.tm_min);
    }
}
