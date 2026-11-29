#include "gps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "gps";
#define GPS_UART UART_NUM_2

static gps_status_t s_st;
static SemaphoreHandle_t s_lock;
static volatile bool s_master;
static volatile int64_t s_last_set_us, s_last_data_us;

static bool checksum_ok(const char *s)
{
    // "$....*hh" : XOR of everything between '$' and '*'
    const char *star = strchr(s, '*');
    if (s[0] != '$' || !star || strlen(star) < 3) return false;
    unsigned char sum = 0;
    for (const char *p = s + 1; p < star; p++) sum ^= (unsigned char)*p;
    return sum == (unsigned char)strtol(star + 1, NULL, 16);
}

// Splits a sentence into comma-separated fields in place (empty fields kept).
static int split(char *s, char **f, int max)
{
    int n = 0;
    char *star = strchr(s, '*');
    if (star) *star = '\0';
    f[n++] = s;
    for (char *p = s; *p && n < max; p++) {
        if (*p == ',') {
            *p = '\0';
            f[n++] = p + 1;
        }
    }
    return n;
}

// ddmm.mmmm + hemisphere -> signed degrees
static double coord(const char *v, const char *hemi, int deg_digits)
{
    if (!v[0]) return 0;
    char d[4] = {0};
    memcpy(d, v, deg_digits);
    double deg = atof(d) + atof(v + deg_digits) / 60.0;
    return (hemi[0] == 'S' || hemi[0] == 'W') ? -deg : deg;
}

static time_t utc_from(const char *hhmmss, const char *ddmmyy)
{
    if (strlen(hhmmss) < 6 || strlen(ddmmyy) < 6) return 0;
    struct tm tm = {0};
    tm.tm_hour = (hhmmss[0] - '0') * 10 + hhmmss[1] - '0';
    tm.tm_min = (hhmmss[2] - '0') * 10 + hhmmss[3] - '0';
    tm.tm_sec = (hhmmss[4] - '0') * 10 + hhmmss[5] - '0';
    tm.tm_mday = (ddmmyy[0] - '0') * 10 + ddmmyy[1] - '0';
    tm.tm_mon = (ddmmyy[2] - '0') * 10 + ddmmyy[3] - '0' - 1;
    tm.tm_year = 100 + (ddmmyy[4] - '0') * 10 + ddmmyy[5] - '0';   // 20yy
    // timegm() without touching TZ: days from civil date.
    int y = tm.tm_year + 1900, m = tm.tm_mon + 1, dd = tm.tm_mday;
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + dd - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097L + doe - 719468L;
    return (time_t)days * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
}

static void handle(char *line)
{
    if (!checksum_ok(line)) return;
    char *f[20];
    int n = split(line, f, 20);
    const char *type = f[0] + 3;   // skip "$GP" / "$GN" / "$GL"...
    s_last_data_us = esp_timer_get_time();

    if (!strcmp(type, "RMC") && n >= 10) {
        // $xxRMC,hhmmss.ss,A,ddmm.mm,N,dddmm.mm,W,speed,course,ddmmyy,...
        bool valid = f[2][0] == 'A';
        time_t t = utc_from(f[1], f[9]);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.data = true;
        if (valid) {
            s_st.lat = coord(f[3], f[4], 2);
            s_st.lon = coord(f[5], f[6], 3);
        }
        s_st.fix = valid;
        if (t) s_st.last_time = t;
        xSemaphoreGive(s_lock);

        // Set the clock from a valid fix only. RMC arrives a few hundred ms after the second it
        // names, so only step the clock when it's more than a second out, to avoid jitter.
        if (s_master && valid && t > 1700000000) {
            struct timeval now;
            gettimeofday(&now, NULL);
            if (llabs((long long)now.tv_sec - (long long)t) > 1) {
                struct timeval tv = {.tv_sec = t, .tv_usec = 300000};
                settimeofday(&tv, NULL);
                ESP_LOGI(TAG, "clock set from GPS");
            }
            s_last_set_us = esp_timer_get_time();
        }
    } else if (!strcmp(type, "GGA") && n >= 8) {
        // $xxGGA,hhmmss,lat,N,lon,W,quality,sats,...
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.data = true;
        s_st.sats = atoi(f[7]);
        xSemaphoreGive(s_lock);
    }
}

static void gps_task(void *arg)
{
    char line[128];
    size_t len = 0;
    uint8_t buf[256];
    bool announced = false;
    for (;;) {
        int n = uart_read_bytes(GPS_UART, buf, sizeof(buf), pdMS_TO_TICKS(200));
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                if (len) {
                    line[len] = '\0';
                    handle(line);
                    len = 0;
                }
            } else if (len < sizeof(line) - 1) {
                line[len++] = c;
            } else {
                len = 0;   // overlong garbage; resync on the next line
            }
        }
        if (!announced && s_st.data) {
            announced = true;
            ESP_LOGI(TAG, "receiving NMEA at %d baud", GPS_BAUD);
        }
        // No sentences for 5 s: receiver unplugged or wrong baud.
        if (esp_timer_get_time() - s_last_data_us > 5000000) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_st.data = s_st.fix = false;
            s_st.sats = 0;
            xSemaphoreGive(s_lock);
        }
    }
}

void gps_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    const uart_config_t cfg = {
        .baud_rate = GPS_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(GPS_UART, 2048, 0, 0, NULL, 0) != ESP_OK ||
        uart_param_config(GPS_UART, &cfg) != ESP_OK ||
        uart_set_pin(GPS_UART, GPS_UART_TX_PIN, GPS_UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "UART setup failed");
        return;
    }
    xTaskCreate(gps_task, "gps", 4096, NULL, 4, NULL);
}

void gps_status(gps_status_t *out)
{
    if (!s_lock) {
        *out = (gps_status_t){0};
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_lock);
}

void gps_set_time_master(bool on) { s_master = on; }

bool gps_time_ok(void)
{
    return s_last_set_us && esp_timer_get_time() - s_last_set_us < 60 * 1000000LL;
}
