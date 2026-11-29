#include "timesrc.h"

#include "esp_log.h"
#include "gps.h"
#include "net.h"
#include "nvs.h"

static const char *TAG = "timesrc";
static volatile timesrc_t s_src = TIMESRC_NTP;

void timesrc_start(void)
{
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("timesrc", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "src", &v) == ESP_OK && v <= TIMESRC_GPS) s_src = v;
        nvs_close(h);
    }
    net_sntp_enable(s_src == TIMESRC_NTP);
    gps_set_time_master(s_src == TIMESRC_GPS);
    ESP_LOGI(TAG, "time from %s", s_src == TIMESRC_GPS ? "GPS" : "NTP");
}

timesrc_t timesrc_get(void) { return s_src; }

void timesrc_set(timesrc_t src)
{
    if (src == s_src) return;
    s_src = src;
    net_sntp_enable(src == TIMESRC_NTP);
    gps_set_time_master(src == TIMESRC_GPS);
    nvs_handle_t h;
    if (nvs_open("timesrc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "src", (uint8_t)src);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "time from %s", src == TIMESRC_GPS ? "GPS" : "NTP");
}

bool timesrc_clock_ok(void)
{
    return s_src == TIMESRC_GPS ? gps_time_ok() : net_time_synced();
}
