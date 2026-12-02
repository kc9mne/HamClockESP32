// WSJT-X UDP listener. WSJT-X serialises its messages with Qt's QDataStream (big-endian):
//   quint32 magic 0xADBCCBDA, quint32 schema, quint32 type, utf8 id, then type-specific fields,
// where utf8 is a quint32 byte count (0xFFFFFFFF = null) followed by the bytes. Only the messages
// needed here are read: 0 heartbeat, 1 status, 2 decode, 5 QSO logged, 6 close.

#include "wsjtx.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "cty.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "net.h"
#include "psk.h"
#include "station.h"
#include "sun.h"

static const char *TAG = "wsjtx";

#define MAGIC        0xADBCCBDAu
#define MAX_HEARD    160
#define MAX_LOGGED   40
#define ALIVE_S      60

static SemaphoreHandle_t s_lock;
static wsjtx_status_t s_st;
static wsjtx_station_t *s_heard, *s_logged;
static int s_heard_n, s_logged_n;
static volatile uint32_t s_gen;

// ---- QDataStream reading ----

typedef struct {
    const uint8_t *p, *end;
    bool ok;
} rd_t;

static uint32_t rd_u32(rd_t *r)
{
    if (r->end - r->p < 4) { r->ok = false; return 0; }
    uint32_t v = (uint32_t)r->p[0] << 24 | (uint32_t)r->p[1] << 16 | (uint32_t)r->p[2] << 8 | r->p[3];
    r->p += 4;
    return v;
}

static uint64_t rd_u64(rd_t *r)
{
    uint64_t hi = rd_u32(r);
    return hi << 32 | rd_u32(r);
}

static uint8_t rd_u8(rd_t *r)
{
    if (r->p >= r->end) { r->ok = false; return 0; }
    return *r->p++;
}

static void rd_skip(rd_t *r, size_t n)
{
    if ((size_t)(r->end - r->p) < n) { r->ok = false; return; }
    r->p += n;
}

// utf8 string into out (truncated to fit, always terminated)
static void rd_str(rd_t *r, char *out, size_t n)
{
    if (n) out[0] = '\0';
    uint32_t len = rd_u32(r);
    if (!r->ok || len == 0xFFFFFFFFu) return;
    if ((uint32_t)(r->end - r->p) < len) { r->ok = false; return; }
    size_t c = len < n - 1 ? len : n - 1;
    memcpy(out, r->p, c);
    out[c] = '\0';
    r->p += len;
}

// QDateTime: QDate (qint64 Julian day), QTime (quint32 ms since midnight), quint8 timespec
// [+ qint32 offset if timespec is 2, or a time-zone id if 3].
static void rd_datetime(rd_t *r)
{
    rd_skip(r, 8 + 4);
    uint8_t spec = rd_u8(r);
    if (spec == 2) rd_skip(r, 4);
    else if (spec == 3) {
        char tz[64];
        rd_str(r, tz, sizeof(tz));
    }
}

// ---- helpers ----

static uint8_t band_from_hz(uint64_t hz)
{
    static const struct { uint32_t lo, hi; uint8_t band; } bands[] = {
        {1800000, 2000000, PSK_BAND_160}, {3500000, 4000000, PSK_BAND_80}, {5330000, 5410000, PSK_BAND_60},
        {7000000, 7300000, PSK_BAND_40}, {10100000, 10150000, PSK_BAND_30}, {14000000, 14350000, PSK_BAND_20},
        {18068000, 18168000, PSK_BAND_17}, {21000000, 21450000, PSK_BAND_15}, {24890000, 24990000, PSK_BAND_12},
        {28000000, 29700000, PSK_BAND_10}, {50000000, 54000000, PSK_BAND_6},
    };
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
        if (hz >= bands[i].lo && hz <= bands[i].hi) return bands[i].band;
    }
    return PSK_BAND_OTHER;
}

static bool is_grid(const char *t)
{
    return strlen(t) == 4 && t[0] >= 'A' && t[0] <= 'R' && t[1] >= 'A' && t[1] <= 'R' &&
           isdigit((unsigned char)t[2]) && isdigit((unsigned char)t[3]) && strcmp(t, "RR73") != 0;
}

// A plausible callsign: letters and digits (and /), at least one of each. Hashed calls arrive
// as <W1ABC> (strip the brackets) or <...> (unknown: rejected).
static bool clean_call(const char *in, char *out, size_t n)
{
    size_t len = strlen(in);
    if (len >= 2 && in[0] == '<' && in[len - 1] == '>') {
        in++;
        len -= 2;
    }
    if (len < 3 || len >= n) return false;
    bool digit = false, alpha = false;
    for (size_t i = 0; i < len; i++) {
        char c = in[i];
        if (isdigit((unsigned char)c)) digit = true;
        else if (isalpha((unsigned char)c)) alpha = true;
        else if (c != '/') return false;
        out[i] = toupper((unsigned char)c);
    }
    out[len] = '\0';
    return digit && alpha;
}

// Finds a station's entry in list (or makes one, evicting the oldest). Lock held.
static wsjtx_station_t *slot(wsjtx_station_t *list, int *count, int max, const char *call)
{
    for (int i = 0; i < *count; i++) {
        if (!strcmp(list[i].call, call)) return &list[i];
    }
    int i = *count;
    if (i < max) {
        (*count)++;
    } else {
        i = 0;
        for (int j = 1; j < max; j++) if (list[j].at < list[i].at) i = j;
    }
    memset(&list[i], 0, sizeof(list[i]));
    strlcpy(list[i].call, call, sizeof(list[i].call));
    return &list[i];
}

static void place(wsjtx_station_t *s, const char *grid)
{
    double lat, lon;
    if (grid && grid[0] && maidenhead_to_latlon(grid, &lat, &lon)) {
        strlcpy(s->grid, grid, sizeof(s->grid));
        s->lat = lat;
        s->lon = lon;
        s->have_pos = s->from_grid = true;
        return;
    }
    if (s->from_grid) return;   // keep a grid heard earlier
    cty_result_t c;
    if (cty_lookup(s->call, &c)) {
        s->lat = c.lat;
        s->lon = c.lon;
        s->have_pos = true;
    }
}

// ---- messages ----

static void on_status(rd_t *r)
{
    // Dial frequency, mode, DX call, report, Tx mode, Tx enabled, transmitting, decoding,
    // Rx DF, Tx DF, DE call, DE grid, ...
    wsjtx_status_t st = s_st;
    st.dial_hz = rd_u64(r);
    rd_str(r, st.mode, sizeof(st.mode));
    rd_str(r, st.dx_call, sizeof(st.dx_call));
    char tmp[32];
    rd_str(r, tmp, sizeof(tmp));   // report
    rd_str(r, tmp, sizeof(tmp));   // Tx mode
    st.tx_enabled = rd_u8(r);
    st.transmitting = rd_u8(r);
    st.decoding = rd_u8(r);
    rd_skip(r, 8);                 // Rx DF, Tx DF
    rd_str(r, st.de_call, sizeof(st.de_call));
    rd_str(r, st.de_grid, sizeof(st.de_grid));
    if (!r->ok) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.dial_hz = st.dial_hz;
    strlcpy(s_st.mode, st.mode, sizeof(s_st.mode));
    strlcpy(s_st.dx_call, st.dx_call, sizeof(s_st.dx_call));
    s_st.tx_enabled = st.tx_enabled;
    s_st.transmitting = st.transmitting;
    s_st.decoding = st.decoding;
    strlcpy(s_st.de_call, st.de_call, sizeof(s_st.de_call));
    strlcpy(s_st.de_grid, st.de_grid, sizeof(s_st.de_grid));
    xSemaphoreGive(s_lock);
}

static void on_decode(rd_t *r)
{
    // New, time (ms), snr, delta time (double), delta freq, mode, message, low confidence, off air
    bool is_new = rd_u8(r);
    rd_skip(r, 4);
    int32_t snr = (int32_t)rd_u32(r);
    rd_skip(r, 8);
    uint32_t df = rd_u32(r);
    char mode[8], msg[64];
    rd_str(r, mode, sizeof(mode));
    rd_str(r, msg, sizeof(msg));
    if (!r->ok || !is_new) return;   // replays of old decodes are skipped

    // Words: "CQ [DX|POTA|NA..] CALL GRID", or "TO FROM GRID|report|RR73|73".
    char copy[64], *w[8];
    int n = 0;
    strlcpy(copy, msg, sizeof(copy));
    for (char *save, *t = strtok_r(copy, " ", &save); t && n < 8; t = strtok_r(NULL, " ", &save)) w[n++] = t;
    if (n < 2) return;
    const char *from, *grid = NULL;
    bool cq = !strcmp(w[0], "CQ"), to_me = false;
    char call[14];
    if (cq) {
        int k = 1;
        if (n >= 3 && strlen(w[1]) <= 4 && !strpbrk(w[1], "0123456789")) k = 2;   // CQ DX / CQ POTA ...
        from = w[k];
        if (n > k + 1 && is_grid(w[k + 1])) grid = w[k + 1];
    } else {
        from = w[1];
        if (n >= 3 && is_grid(w[2])) grid = w[2];
        char to[14];
        to_me = clean_call(w[0], to, sizeof(to)) && !strcasecmp(to, station_call());
    }
    if (!clean_call(from, call, sizeof(call)) || !strcasecmp(call, station_call())) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    wsjtx_station_t *s = slot(s_heard, &s_heard_n, MAX_HEARD, call);
    s->snr = snr < -99 ? -99 : snr > 99 ? 99 : snr;
    s->band = band_from_hz(s_st.dial_hz + df);
    strlcpy(s->mode, mode[0] && mode[0] != '~' && mode[0] != '+' ? mode : s_st.mode, sizeof(s->mode));
    s->at = time(NULL);
    s->cq = cq;
    if (to_me) s->to_me = true;
    strlcpy(s->msg, msg, sizeof(s->msg));
    place(s, grid);
    for (int i = 0; i < s_logged_n; i++) {
        if (!strcmp(s_logged[i].call, call)) s->logged = true;
    }
    s_gen++;
    xSemaphoreGive(s_lock);
}

static void on_logged(rd_t *r)
{
    // Date/time off, DX call, DX grid, Tx frequency, mode, ...
    rd_datetime(r);
    char raw[16], call[14], grid[8], mode[8];
    rd_str(r, raw, sizeof(raw));
    rd_str(r, grid, sizeof(grid));
    uint64_t hz = rd_u64(r);
    rd_str(r, mode, sizeof(mode));
    if (!r->ok || !clean_call(raw, call, sizeof(call))) return;
    grid[4] = '\0';
    for (char *c = grid; *c; c++) *c = toupper((unsigned char)*c);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    wsjtx_station_t *q = slot(s_logged, &s_logged_n, MAX_LOGGED, call);
    q->at = time(NULL);
    q->band = band_from_hz(hz);
    strlcpy(q->mode, mode, sizeof(q->mode));
    q->logged = true;
    place(q, is_grid(grid) ? grid : NULL);
    for (int i = 0; i < s_heard_n; i++) {
        if (!strcmp(s_heard[i].call, call)) {
            s_heard[i].logged = true;
            if (!q->from_grid && s_heard[i].from_grid) place(q, s_heard[i].grid);
        }
    }
    s_gen++;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "logged %s %s", call, mode);
}

static void handle(const uint8_t *buf, size_t len)
{
    rd_t r = {.p = buf, .end = buf + len, .ok = true};
    if (rd_u32(&r) != MAGIC) return;
    uint32_t schema = rd_u32(&r);
    uint32_t type = rd_u32(&r);
    char id[24];
    rd_str(&r, id, sizeof(id));
    if (!r.ok || schema < 2) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool was_alive = s_st.last && time(NULL) - s_st.last < ALIVE_S;
    s_st.last = time(NULL);
    s_st.packets++;
    strlcpy(s_st.id, id, sizeof(s_st.id));
    if (type == 6) s_st.last = 0;   // WSJT-X closed
    s_gen++;
    xSemaphoreGive(s_lock);
    if (!was_alive && type != 6) ESP_LOGI(TAG, "hearing %s", id);

    switch (type) {
    case 1: on_status(&r); break;
    case 2: on_decode(&r); break;
    case 5: on_logged(&r); break;
    default: break;
    }
}

// ---- socket ----

static void task(void *arg)
{
    static uint8_t buf[1500];
    for (;;) {
        if (net_state() != NET_CONNECTED || !net_ip()[0]) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        char ip[16];
        strlcpy(ip, net_ip(), sizeof(ip));
        int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s < 0) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(WSJTX_PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
        if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            ESP_LOGE(TAG, "can't bind UDP %d", WSJTX_PORT);
            close(s);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        struct ip_mreq mreq = {0};
        inet_aton(WSJTX_MCAST, &mreq.imr_multiaddr);
        inet_aton(ip, &mreq.imr_interface);
        if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
            ESP_LOGW(TAG, "can't join %s; direct packets only", WSJTX_MCAST);
        }
        struct timeval tv = {.tv_sec = 1};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ESP_LOGI(TAG, "listening on UDP %d (%s and %s)", WSJTX_PORT, ip, WSJTX_MCAST);

        // Until the network drops or the address changes (then the group is joined again).
        while (net_state() == NET_CONNECTED && !strcmp(ip, net_ip())) {
            int n = recv(s, buf, sizeof(buf), 0);
            if (n > 0) handle(buf, n);
        }
        close(s);
    }
}

void wsjtx_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_heard = heap_caps_calloc(MAX_HEARD, sizeof(wsjtx_station_t), MALLOC_CAP_SPIRAM);
    s_logged = heap_caps_calloc(MAX_LOGGED, sizeof(wsjtx_station_t), MALLOC_CAP_SPIRAM);
    if (!s_lock || !s_heard || !s_logged) {
        ESP_LOGE(TAG, "no memory");
        return;
    }
    xTaskCreate(task, "wsjtx", 4096, NULL, 3, NULL);
}

void wsjtx_status(wsjtx_status_t *out)
{
    if (!s_lock) {
        *out = (wsjtx_status_t){0};
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_lock);
    out->alive = out->last && time(NULL) - out->last < ALIVE_S;
}

static int newest_first(wsjtx_station_t *list, int count, wsjtx_station_t *out, int max, int max_age_s)
{
    time_t now = time(NULL);
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        if (max_age_s > 0 && now - list[i].at > max_age_s) continue;
        // insertion into out, newest first, keeping the newest max
        int j;
        if (n < max) j = n++;
        else if (out[max - 1].at >= list[i].at) continue;
        else j = max - 1;
        while (j > 0 && out[j - 1].at < list[i].at) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = list[i];
    }
    xSemaphoreGive(s_lock);
    return n;
}

int wsjtx_heard(wsjtx_station_t *out, int max, int max_age_s)
{
    if (!s_lock || max <= 0) return 0;
    return newest_first(s_heard, s_heard_n, out, max, max_age_s);
}

int wsjtx_logged(wsjtx_station_t *out, int max)
{
    if (!s_lock || max <= 0) return 0;
    return newest_first(s_logged, s_logged_n, out, max, 0);
}

uint32_t wsjtx_generation(void) { return s_gen; }
