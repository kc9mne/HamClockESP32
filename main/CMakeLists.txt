idf_component_register(
    SRCS "main.c" "board.c" "contests.c" "cty.c" "cty_data.c" "display.c" "fwupdate.c" "health.c" "dx.c" "gps.c" "greyline.c" "http.c" "icons.c" "map_data.c" "net.c" "nexrad_data.c" "ota.c" "page_bandplan.c" "page_beacons.c" "page_contests.c" "page_dxlist.c" "page_ota.c" "page_radar.c" "page_sats.c" "page_settings.c" "page_spacewx.c" "pages.c" "pota.c" "psk.c" "radar.c" "sat.c" "settings.c" "sgp4.c" "solar.c" "station.c" "sun.c" "swx.c" "timesrc.c" "ui.c"
    INCLUDE_DIRS "."
    REQUIRES app_update esp_https_ota esp_driver_gpio esp_driver_ledc esp_hw_support esp_driver_i2c esp_driver_uart esp_event esp_http_client json mqtt mbedtls esp_lcd esp_netif esp_timer esp_wifi nvs_flash
             lvgl esp_lvgl_port espressif__esp_lcd_touch_gt911)
