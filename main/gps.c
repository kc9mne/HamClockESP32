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

// Satellites in view. GSV comes as a numbered group of sentences per constellation; each group is
// gathered in s_build[sys] and copied to s_view[sys] when its last sentence arrives, so a reader
// never sees a half-updated set. GSA lists the PRNs used in the fix, per constellation.
typedef struct {
    gps_sat_t sat[GPS_MAX_SATS];
    int n;
    int64_t at_us;
} sat_set_t;
static sat_set_t s_view[GPS_SYS_COUNT], s_build[GPS_SYS_COUNT];
#define USED_MAX 16
static uint8_t s_used[GPS_SYS_COUNT + 1][USED_MAX];   // last slot: GSA with no constellation given
static int s_used_n[GPS_SYS_COUNT + 1];
static int64_t s_used_at[GPS_SYS_COUNT + 1];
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

static int sys_from_talker(const char *t)
{
    if (!strncmp(t, "GP", 2)) return GPS_SYS_GPS;
    if (!strncmp(t, "GL", 2)) return GPS_SYS_GLONASS;
    if (!strncmp(t, "GA", 2)) return GPS_SYS_GALILEO;
    if (!strncmp(t, "BD", 2) || !strncmp(t, "GB", 2)) return GPS_SYS_BEIDOU;
    if (!strncmp(t, "GQ", 2) || !strncmp(t, "QZ", 2)) return GPS_SYS_QZSS;
    return -1;   // "GN": combined, constellation not given by the talker
}

// NMEA 4.10+ system ID (the last field of GSA and GSV)
static int sys_from_id(int id)
{
    switch (id) {
    case 1: return GPS_SYS_GPS;
    case 2: return GPS_SYS_GLONASS;
    case 3: return GPS_SYS_GALILEO;
    case 4: return GPS_SYS_BEIDOU;
    case 5: return GPS_SYS_QZSS;
    default: return GPS_SYS_OTHER;
    }
}

// Logs each kind of sentence the receiver sends, once, to help with odd modules.
static void note_type(const char *head)
{
    static char seen[24][6];
    static int n;
    for (int i = 0; i < n; i++) if (!strcmp(seen[i], head)) return;
    if (n >= 24) return;
    strlcpy(seen[n++], head, sizeof(seen[0]));
    ESP_LOGI(TAG, "receiver sends %s", head);
}

static void handle_gsv(char **f, int n)
{
    // $xxGSV,total,num,in_view, {prn,elev,az,snr} x up to 4 [,signal_id]; the talker is the system
    if (n < 4) return;
    int sys = sys_from_talker(f[0] + 1);
    int groups = (n - 4) / 4;
    if (sys < 0) sys = GPS_SYS_OTHER;   // (a trailing odd field is the signal ID, not the system)
    int total = atoi(f[1]), num = atoi(f[2]);
    sat_set_t *b = &s_build[sys];
    if (num == 1) b->n = 0;
    for (int g = 0; g < groups && g < 4; g++) {
        char **q = &f[4 + g * 4];
        if (!q[0][0] || b->n >= GPS_MAX_SATS) continue;
        gps_sat_t *st = &b->sat[b->n++];
        st->sys = sys;
        st->prn = atoi(q[0]);
        st->elev = q[1][0] ? atoi(q[1]) : -1;
        st->az = q[2][0] ? atoi(q[2]) : -1;
        st->snr = q[3][0] ? atoi(q[3]) : -1;
        st->used = false;
    }
    if (num == total) {
        // Some receivers send one group per signal (L1, L5...): merge into what's there this second.
        xSemaphoreTake(s_lock, portMAX_DELAY);
        sat_set_t *v = &s_view[sys];
        int64_t now = esp_timer_get_time();
        if (now - v->at_us > 500000) v->n = 0;
        for (int i = 0; i < b->n; i++) {
            int j = 0;
            while (j < v->n && v->sat[j].prn != b->sat[i].prn) j++;
            if (j == v->n) {
                if (v->n >= GPS_MAX_SATS) continue;
                v->sat[v->n++] = b->sat[i];
            } else if (b->sat[i].snr > v->sat[j].snr) {
                v->sat[j].snr = b->sat[i].snr;
            }
        }
        v->at_us = now;
        xSemaphoreGive(s_lock);
        b->n = 0;
    }
}

static void handle_gsa(char **f, int n)
{
    // $xxGSA,mode,fix,prn x 12,pdop,hdop,vdop[,system_id]
    if (n < 18) return;
    int sys = sys_from_talker(f[0] + 1);
    if (sys < 0) sys = n >= 19 && f[18][0] ? sys_from_id(atoi(f[18])) : GPS_SYS_COUNT;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.fix_type = atoi(f[2]);
    if (f[16][0]) s_st.hdop = atof(f[16]);
    int k = 0;
    for (int i = 3; i < 15 && k < USED_MAX; i++) {
        if (f[i][0]) s_used[sys][k++] = atoi(f[i]);
    }
    s_used_n[sys] = k;
    s_used_at[sys] = esp_timer_get_time();
    xSemaphoreGive(s_lock);
}

static void handle(char *line)
{
    if (!checksum_ok(line)) return;
    char *f[24];
    int n = split(line, f, 24);
    if (strlen(f[0]) < 6) return;
    const char *type = f[0] + 3;   // skip "$GP" / "$GN" / "$GL"...
    s_last_data_us = esp_timer_get_time();
    note_type(f[0] + 1);

    if (!strcmp(type, "RMC") && n >= 10) {
        // $xxRMC,hhmmss.ss,A,ddmm.mm,N,dddmm.mm,W,speed,course,ddmmyy,...
        bool valid = f[2][0] == 'A';
        time_t t = utc_from(f[1], f[9]);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.data = true;
        if (valid) {
            s_st.lat = coord(f[3], f[4], 2);
            s_st.lon = coord(f[5], f[6], 3);
            s_st.speed_kmh = f[7][0] ? atof(f[7]) * 1.852f : 0;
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
        // $xxGGA,hhmmss,lat,N,lon,W,quality,sats,hdop,alt,M,...
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.data = true;
        s_st.sats = atoi(f[7]);
        if (n >= 10 && f[8][0]) s_st.hdop = atof(f[8]);
        s_st.have_alt = n >= 10 && f[9][0] && atoi(f[6]) > 0;
        if (s_st.have_alt) s_st.alt_m = atof(f[9]);
        xSemaphoreGive(s_lock);
    } else if (!strcmp(type, "GSV")) {
        handle_gsv(f, n);
    } else if (!strcmp(type, "GSA")) {
        handle_gsa(f, n);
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
            s_st.data = s_st.fix = s_st.have_alt = false;
            s_st.sats = s_st.fix_type = 0;
            s_st.hdop = 0;
            for (int i = 0; i < GPS_SYS_COUNT; i++) s_view[i].n = 0;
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

int gps_sats(gps_sat_t *out, int max)
{
    if (!s_lock) return 0;
    int n = 0;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int sys = 0; sys < GPS_SYS_COUNT; sys++) {
        const sat_set_t *v = &s_view[sys];
        if (now - v->at_us > 5000000) continue;   // that constellation's GSV stopped
        for (int i = 0; i < v->n && n < max; i++) {
            gps_sat_t st = v->sat[i];
            // Used in the fix: its PRN is in this constellation's GSA (or a GSA that doesn't say).
            for (int u = 0; u <= GPS_SYS_COUNT && !st.used; u++) {
                if ((u != sys && u != GPS_SYS_COUNT) || now - s_used_at[u] > 5000000) continue;
                for (int k = 0; k < s_used_n[u]; k++) {
                    if (s_used[u][k] == st.prn) st.used = true;
                }
            }
            out[n++] = st;
        }
    }
    xSemaphoreGive(s_lock);
    return n;
}
