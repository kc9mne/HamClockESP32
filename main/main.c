// ShackClock: a greyline world clock for the Elecrow CrowPanel Advanced 5" ESP32-P4.

#include <stdlib.h>
#include <time.h>

#include "config.h"
#include "display.h"
#include "dx.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fwupdate.h"
#include "gps.h"
#include "greyline.h"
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

static const char *TAG = "main";

void app_main(void)
{
    ESP_LOGI(TAG, "ShackClock starting");
    // Settings, caches and the Wi-Fi driver all live in NVS.
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    settings_load();   // also sets the time zone
    station_load();

    ESP_ERROR_CHECK(greyline_init());
    ESP_ERROR_CHECK(display_init());
    ESP_ERROR_CHECK(ui_start());
    ESP_ERROR_CHECK(display_set_backlight(settings_brightness()));

    net_start();
    gps_start();
    timesrc_start();   // after net_start: it turns SNTP on or off
    solar_start();
    psk_start();
    sat_start();
    dx_start();
    pota_start();
    ota_start();
    radar_start();
    swx_start();
    contests_start();
    fwupdate_start();

    ESP_LOGI(TAG, "free memory: internal %u KB (largest block %u KB), PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
