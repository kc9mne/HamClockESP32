#include "dx.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "cty.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "net.h"
#include "psk.h"
#include "station.h"

static const char *TAG = "dx";

// Tried in order; the first that accepts a connection is used until it drops.
static const struct { const char *host; int port; } s_nodes[] = {
    {"dxc.ve7cc.net", 23},
    {"dxc.nc7j.com", 7373},
    {"w3lpl.net", 7373},
};
#define NODE_COUNT (int)(sizeof(s_nodes) / sizeof(s_nodes[0]))

static dx_spot_t *s_spots;
static int s_count;
static uint32_t s_gen;
static SemaphoreHandle_t s_lock;
static volatile bool s_connected;
static char s_node[48] = "";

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

static void expire_locked(time_t now)
{
    int w = 0;
    for (int i = 0; i < s_count; i++) {
        if (now - s_spots[i].t < DX_WINDOW_S) s_spots[w++] = s_spots[i];
    }
    if (w != s_count) {
        s_count = w;
        s_gen++;
    }
}

static void add_spot(const dx_spot_t *sp)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    expire_locked(sp->t);
    // Kept newest-first. A re-spot of the same station on the same band replaces the old one.
    int i;
    for (i = 0; i < s_count; i++) {
        if (s_spots[i].band == sp->band && !strcmp(s_spots[i].call, sp->call)) break;
    }
    if (i == s_count && s_count < DX_MAX_SPOTS) s_count++;
    if (i == s_count) i = s_count - 1;   // full: drop the oldest
    memmove(&s_spots[1], &s_spots[0], i * sizeof(dx_spot_t));
    s_spots[0] = *sp;
    s_gen++;
    int count = s_count;
    xSemaphoreGive(s_lock);

    static time_t last_log;
    if (sp->t - last_log >= 60) {
        last_log = sp->t;
        ESP_LOGI(TAG, "%d spots in last %d min; latest %s %.1f kHz by %s \"%s\"", count, DX_WINDOW_S / 60,
                 sp->call, sp->freq_hz / 1000.0, sp->spotter, sp->comment);
    }
}

// "DX de W3LPL:     14025.0  JA1XYZ       CW 599 up 2                 1234Z"
static void parse_line(char *line)
{
    if (strncmp(line, "DX de ", 6) != 0) return;
    char spotter[16], call[16];
    float khz;
    int used = 0;
    if (sscanf(line + 6, "%15[^:]: %f %15s %n", spotter, &khz, call, &used) < 3 || khz < 1000) return;

    dx_spot_t sp = {0};
    cty_result_t loc;
    if (!cty_lookup(call, &loc)) return;   // unknown prefix: can't place it
    sp.lat = loc.lat;
    sp.lon = loc.lon;
    sp.freq_hz = (uint32_t)(khz * 1000.0f + 0.5f);
    sp.band = band_for((uint32_t)khz);
    sp.t = time(NULL);
    strlcpy(sp.call, call, sizeof(sp.call));
    strlcpy(sp.spotter, spotter, sizeof(sp.spotter));

    // The comment runs up to the trailing "1234Z" timestamp.
    char *c = line + 6 + used;
    char *end = c + strlen(c);
    while (end > c && isspace((unsigned char)end[-1])) end--;
    if (end - c >= 5 && end[-1] == 'Z' && isdigit((unsigned char)end[-2])) end -= 5;
    while (end > c && isspace((unsigned char)end[-1])) end--;
    size_t n = end - c < (int)sizeof(sp.comment) - 1 ? (size_t)(end - c) : sizeof(sp.comment) - 1;
    memcpy(sp.comment, c, n);
    sp.comment[n] = '\0';

    add_spot(&sp);
    ESP_LOGD(TAG, "%s %.1f by %s", sp.call, khz, sp.spotter);
}

static int connect_node(int i)
{
    char port[8];
    snprintf(port, sizeof(port), "%d", s_nodes[i].port);
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res = NULL;
    if (getaddrinfo(s_nodes[i].host, port, &hints, &res) != 0 || !res) return -1;
    int fd = socket(res->ai_family, res->ai_socktype, 0);
    if (fd >= 0) {
        struct timeval tv = {.tv_sec = 10};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    return fd;
}

static void session(int fd)
{
    char call[16];
    uint32_t station_gen = station_generation();
    strlcpy(call, station_call(), sizeof(call));
    char buf[512], line[256];
    size_t llen = 0;
    bool logged_in = false;
    TickType_t start = xTaskGetTickCount();
    struct timeval tv = {.tv_sec = 1};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    TickType_t last_rx = xTaskGetTickCount();

    for (;;) {
        int n = recv(fd, buf, sizeof(buf), 0);
        if (n == 0) return;                                        // closed by the node
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return;
        if (n > 0) last_rx = xTaskGetTickCount();
        // Most nodes prompt "login:" or "call:"; some just wait. Send the call after either.
        if (!logged_in && (n > 0 || xTaskGetTickCount() - start > pdMS_TO_TICKS(3000))) {
            bool prompt = false;
            for (int i = 0; i + 4 < n; i++) {
                if (!strncasecmp(buf + i, "login", 5) || !strncasecmp(buf + i, "call", 4)) prompt = true;
            }
            if (prompt || xTaskGetTickCount() - start > pdMS_TO_TICKS(3000)) {
                char out[24];
                int len = snprintf(out, sizeof(out), "%s\r\n", call);
                send(fd, out, len, 0);
                logged_in = true;
                s_connected = true;
                ESP_LOGI(TAG, "logged in to %s as %s", s_node, call);
            }
        }
        for (int i = 0; i < n; i++) {
            char ch = buf[i];
            if (ch == '\r' || ch == '\n') {
                if (llen) {
                    line[llen] = '\0';
                    parse_line(line);
                    llen = 0;
                }
            } else if (llen < sizeof(line) - 1 && (unsigned char)ch >= 0x20) {
                line[llen++] = ch;
            }
        }
        // Quiet for 10 minutes usually means a dead connection; reconnect.
        if (xTaskGetTickCount() - last_rx > pdMS_TO_TICKS(10 * 60 * 1000)) return;
        // Callsign changed on the touch screen: log in again with the new one.
        if (station_generation() != station_gen) return;
    }
}

static void dx_task(void *arg)
{
    int node = 0, failures = 0;
    for (;;) {
        if (net_state() != NET_CONNECTED) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        snprintf(s_node, sizeof(s_node), "%s:%d", s_nodes[node].host, s_nodes[node].port);
        int fd = connect_node(node);
        if (fd >= 0) {
            failures = 0;
            session(fd);
            close(fd);
            s_connected = false;
            ESP_LOGW(TAG, "%s disconnected", s_node);
        } else {
            ESP_LOGW(TAG, "can't reach %s", s_node);
            node = (node + 1) % NODE_COUNT;
            failures++;
        }
        vTaskDelay(pdMS_TO_TICKS((failures > NODE_COUNT ? 120 : 15) * 1000));
    }
}

void dx_start(void)
{
    s_spots = heap_caps_calloc(DX_MAX_SPOTS, sizeof(dx_spot_t), MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    if (!s_spots || !s_lock) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    xTaskCreate(dx_task, "dx", 6144, NULL, 3, NULL);
}

bool dx_connected(void) { return s_connected; }
const char *dx_node(void) { return s_node; }

int dx_get_spots(dx_spot_t *out, int max)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    expire_locked(time(NULL));
    int n = s_count < max ? s_count : max;
    memcpy(out, s_spots, n * sizeof(dx_spot_t));
    xSemaphoreGive(s_lock);
    return n;
}

uint32_t dx_generation(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        expire_locked(time(NULL));
        xSemaphoreGive(s_lock);
    }
    return s_gen;
}
