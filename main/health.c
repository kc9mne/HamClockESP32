#include "health.h"

#include <stdio.h>
#include <string.h>

#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "health";

#define UI_STALL_S     30    // screen not updated for this long: restart
#define TOUCH_DEAD_S   120   // touch controller not answering (bus resets didn't help): restart
#define NVS_NS         "diag"

volatile const char *health_where;
static volatile uint32_t s_beat;
static char s_why[96];
static time_t s_when;

static void uptime_text(char *buf, size_t n)
{
    int64_t s = esp_timer_get_time() / 1000000;
    if (s >= 86400) snprintf(buf, n, "%lld d %lld h", s / 86400, s % 86400 / 3600);
    else if (s >= 3600) snprintf(buf, n, "%lld h %lld min", s / 3600, s % 3600 / 60);
    else snprintf(buf, n, "%lld min", s / 60);
}

static void save(const char *why, time_t when, bool ours)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "why", why);
    nvs_set_i64(h, "when", when);
    nvs_set_u8(h, "ours", ours);
    nvs_commit(h);
    nvs_close(h);
}

void health_boot(void)
{
    nvs_handle_t h;
    uint8_t ours = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_why);
        int64_t when = 0;
        if (nvs_get_str(h, "why", s_why, &n) != ESP_OK) s_why[0] = 0;
        nvs_get_i64(h, "when", &when);
        nvs_get_u8(h, "ours", &ours);
        s_when = when;
        nvs_close(h);
    }

    esp_reset_reason_t r = esp_reset_reason();
    const char *crash = NULL;
    switch (r) {
    case ESP_RST_PANIC: crash = "Crashed (software fault)"; break;
    case ESP_RST_INT_WDT: crash = "Crashed (interrupt watchdog)"; break;
    case ESP_RST_TASK_WDT: crash = "Crashed (task watchdog)"; break;
    case ESP_RST_WDT: crash = "Crashed (watchdog)"; break;
    case ESP_RST_BROWNOUT: crash = "Supply voltage dipped (brownout)"; break;
    default: break;
    }
    if (crash) {
        strlcpy(s_why, crash, sizeof(s_why));
        s_when = 0;   // the clock wasn't set yet; the crash happened in the previous run
        save(s_why, 0, false);
    } else if (ours && r == ESP_RST_SW) {
        save(s_why, s_when, false);   // our own restart: keep the record, clear the flag
    }
    ESP_LOGI(TAG, "reset reason %d; last unexpected restart: %s", (int)r, s_why[0] ? s_why : "none");
}

bool health_last(char *buf, size_t n, time_t *when)
{
    if (!s_why[0]) return false;
    strlcpy(buf, s_why, n);
    *when = s_when;
    return true;
}

static void restart_because(const char *what)
{
    char up[24];
    uptime_text(up, sizeof(up));
    snprintf(s_why, sizeof(s_why), "%s after %s", what, up);
    time_t now = time(NULL);
    s_when = now > 1700000000 ? now : 0;
    ESP_LOGE(TAG, "%s; restarting", s_why);
    save(s_why, s_when, true);
    vTaskDelay(pdMS_TO_TICKS(200));   // let the log line out
    esp_restart();
}

static void beat(lv_timer_t *t) { s_beat++; }

static void monitor(void *arg)
{
    TaskHandle_t lvgl = xTaskGetHandle("taskLVGL");
    uint32_t last = s_beat;
    int64_t last_us = esp_timer_get_time();
    for (unsigned n = 1;; n++) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        int64_t now = esp_timer_get_time();
        if (n % 150 == 0 || n == 15) {   // at 30 s, then every 5 min
            ESP_LOGI(TAG, "internal RAM free %u KB (lowest %u KB, largest block %u KB)",
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        }
        if (s_beat != last) {
            last = s_beat;
            last_us = now;
        } else if (now - last_us > UI_STALL_S * 1000000LL) {
            const char *where = (const char *)health_where;
            eTaskState st = lvgl ? eTaskGetState(lvgl) : eInvalid;
            char what[64];
            snprintf(what, sizeof(what), "Screen froze (%s%s%s)",
                     st == eBlocked ? "display task waiting" : st == eSuspended ? "display task suspended"
                                                                  : "display task busy",
                     where ? " in " : "", where ? where : "");
            restart_because(what);
        }

        int64_t ok_us;
        uint32_t resets;
        if (display_touch_status(&ok_us, &resets) && now - ok_us > TOUCH_DEAD_S * 1000000LL) {
            char what[64];
            snprintf(what, sizeof(what), "Touch stopped answering (%lu bus resets)", (unsigned long)resets);
            restart_because(what);
        }
    }
}

void health_start(void)
{
    lvgl_port_lock(0);
    lv_timer_create(beat, 1000, NULL);
    lvgl_port_unlock();
    xTaskCreate(monitor, "health", 4096, NULL, configMAX_PRIORITIES - 2, NULL);
}
