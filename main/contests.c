#include "contests.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sun.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "timesrc.h"
static const char *TAG = "contests";
#endif

#define FEED_URL  "https://www.contestcalendar.com/calendar.rss"
#define REFRESH_S 3600

static int month_index(const char *m)
{
    static const char *names = "JanFebMarAprMayJunJulAugSepOctNovDec";
    for (int i = 0; i < 12; i++) {
        if (!strncmp(m, names + i * 3, 3)) return i + 1;
    }
    return 0;
}

// "Nov 28" in the year closest to now (the calendar spans a week or two either side of today).
static time_t date_near(int mon, int day, time_t now)
{
    struct tm t;
    gmtime_r(&now, &t);
    int year = t.tm_year + 1900;
    time_t best = 0;
    long best_diff = 0;
    for (int y = year - 1; y <= year + 1; y++) {
        time_t d = (time_t)days_from_civil(y, mon, day) * 86400;
        long diff = labs((long)(d - now));
        if (!best || diff < best_diff) {
            best = d;
            best_diff = diff;
        }
    }
    return best;
}

// One period: "0000Z-0100Z, Nov 30" or "0000Z, Nov 28 to 2400Z, Nov 29".
static bool parse_period(const char *s, time_t now, time_t *start, time_t *end)
{
    int h1, m1, h2, m2, d1, d2;
    char mon1[4], mon2[4];
    if (sscanf(s, "%2d%2dZ-%2d%2dZ, %3s %d", &h1, &m1, &h2, &m2, mon1, &d1) == 6) {
        time_t day = date_near(month_index(mon1), d1, now);
        *start = day + h1 * 3600 + m1 * 60;
        *end = day + h2 * 3600 + m2 * 60;
        if (*end <= *start) *end += 86400;   // runs past midnight
        return month_index(mon1) > 0;
    }
    if (sscanf(s, "%2d%2dZ, %3s %d to %2d%2dZ, %3s %d", &h1, &m1, mon1, &d1, &h2, &m2, mon2, &d2) == 8) {
        *start = date_near(month_index(mon1), d1, now) + h1 * 3600 + m1 * 60;
        *end = date_near(month_index(mon2), d2, now) + h2 * 3600 + m2 * 60;   // 2400Z works out naturally
        return month_index(mon1) > 0 && month_index(mon2) > 0;
    }
    return false;
}

int contests_parse_when(const char *when, time_t now, time_t *start, time_t *end, bool *running)
{
    int n = 0;
    *running = false;
    const char *p = when;
    while (p && *p) {
        time_t s, e;
        if (parse_period(p, now, &s, &e)) {
            if (!n || s < *start) *start = s;
            if (!n || e > *end) *end = e;
            if (now >= s && now < e) *running = true;
            n++;
        }
        p = strstr(p, " and ");
        if (p) p += 5;
    }
    return n;
}

#ifdef ESP_PLATFORM

static contest_t *s_list;
static int s_count;
static uint32_t s_gen;
static SemaphoreHandle_t s_lock;

// Copies the text between <tag> and </tag> after p, decoding the few XML entities the feed uses.
static const char *tag_text(const char *p, const char *tag, char *out, size_t n)
{
    char open[16], close[16];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *a = strstr(p, open), *b;
    if (!a || !(b = strstr(a, close))) return NULL;
    a += strlen(open);
    size_t o = 0;
    while (a < b && o + 1 < n) {
        static const struct { const char *ent; char c; } ents[] = {
            {"&amp;", '&'}, {"&apos;", '\''}, {"&#39;", '\''}, {"&quot;", '"'}, {"&lt;", '<'}, {"&gt;", '>'}};
        bool matched = false;
        for (size_t i = 0; *a == '&' && i < sizeof(ents) / sizeof(ents[0]); i++) {
            size_t l = strlen(ents[i].ent);
            if (!strncmp(a, ents[i].ent, l)) {
                out[o++] = ents[i].c;
                a += l;
                matched = true;
                break;
            }
        }
        if (!matched) out[o++] = *a++;
    }
    out[o] = '\0';
    return b + strlen(close);
}

static int cmp_start(const void *a, const void *b)
{
    time_t x = ((const contest_t *)a)->start, y = ((const contest_t *)b)->start;
    return x < y ? -1 : x > y;
}

static bool fetch(void)
{
    char *body;
    size_t len;
    if (!http_get(FEED_URL, &body, &len)) return false;
    static contest_t tmp[CONTEST_MAX];
    int n = 0;
    time_t now = time(NULL);
    for (const char *p = strstr(body, "<item>"); p && n < CONTEST_MAX; p = strstr(p, "<item>")) {
        contest_t c = {0};
        const char *q = tag_text(p, "title", c.name, sizeof(c.name));
        if (!q || !tag_text(p, "description", c.when, sizeof(c.when))) break;
        if (contests_parse_when(c.when, now, &c.start, &c.end, &c.running) && c.end > now) tmp[n++] = c;
        p += 6;
    }
    heap_caps_free(body);
    qsort(tmp, n, sizeof(tmp[0]), cmp_start);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_list, tmp, n * sizeof(tmp[0]));
    s_count = n;
    s_gen++;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%d upcoming contests", n);
    return true;
}

static void contests_task(void *arg)
{
    for (;;) {
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        bool ok = fetch();
        vTaskDelay(pdMS_TO_TICKS((ok ? REFRESH_S : 300) * 1000));
    }
}

void contests_start(void)
{
    s_list = heap_caps_calloc(CONTEST_MAX, sizeof(contest_t), MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    if (s_list && s_lock) xTaskCreate(contests_task, "contests", 6144, NULL, 3, NULL);
}

int contests_get(contest_t *out, int max)
{
    if (!s_lock) return 0;
    time_t now = time(NULL);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < s_count && n < max; i++) {
        if (s_list[i].end <= now) continue;   // finished since the last download
        out[n] = s_list[i];
        bool dummy;
        time_t s, e;
        contests_parse_when(out[n].when, now, &s, &e, &dummy);
        out[n].running = dummy;               // re-evaluate "on now" against the current time
        n++;
    }
    xSemaphoreGive(s_lock);
    return n;
}

uint32_t contests_generation(void) { return s_gen; }

#endif
