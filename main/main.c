// ShackClock: a greyline world clock for the Elecrow CrowPanel Advanced 5" ESP32-P4.

#include <stdlib.h>
#include <time.h>

#include "battery.h"
#include "config.h"
#include "display.h"
#include "dx.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fwupdate.h"
#include "gps.h"
#include "greyline.h"
#include "health.h"
#include "sat.h"
#include "nvs_flash.h"
#include "net.h"
#include "ota.h"
#include "settings.h"
#include "pota.h"
#include "psk.h"
#include "contests.h"
#include "radar.h"
#include "swx.h"
#include "solar.h"
#include "station.h"
#include "timesrc.h"
#include "ui.h"
#include "wsjtx.h"

static const char *TAG = "main";

// cJSON makes one small allocation per value. Parsing a big feed means thousands of them, and
// small blocks normally come from internal RAM, which the Wi-Fi driver needs. Keep them in PSRAM.
static void *json_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }

void app_main(void)
{
    ESP_LOGI(TAG, "ShackClock starting");
    cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = json_malloc, .free_fn = free});
    // Settings, caches and the Wi-Fi driver all live in NVS.
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    health_boot();
    settings_load();   // also sets the time zone
    station_load();

    ESP_ERROR_CHECK(greyline_init());
    ESP_ERROR_CHECK(display_init());
    ESP_ERROR_CHECK(ui_start());
    if (display_set_backlight(settings_brightness()) != ESP_OK) ESP_LOGW(TAG, "backlight not set");
    health_start();
    battery_start();

    net_start();
    gps_start();
    wsjtx_start();
    timesrc_start();   // after net_start: it turns SNTP on or off
    solar_start();
    psk_start();
    sat_start();
    dx_start();
    pota_start();
    ota_start();
    // radar_start();   // radar page left out for now: see ui.c
    swx_start();
    contests_start();
    fwupdate_start();

    ESP_LOGI(TAG, "free memory: internal %u KB (largest block %u KB), PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
