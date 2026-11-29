// Display bring-up for the Elecrow CrowPanel Advanced 5" ESP32-P4 (800x480 RGB parallel panel).
// Panel timings and pins match the board's published examples; the backlight is driven by the
// on-board STC8 helper MCU over I2C (see board.c).

#include "display.h"

#include "board.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "display";

// The board wires DATA0-4 to blue and DATA11-15 to red, which is LVGL's native RGB565 order,
// so no byte swap should be needed. Flip this to 1 if the start-up colour bars come out wrong.
#define DISPLAY_SWAP_BYTES 0

#define LCD_PCLK_HZ (18 * 1000 * 1000)

#define TOUCH_GPIO_RST 36
#define TOUCH_GPIO_INT 42

static esp_lcd_panel_handle_t s_panel;
static lv_display_t *s_disp;

static esp_err_t panel_init(void)
{
    esp_lcd_rgb_panel_config_t cfg = {
        .data_width = 16,
        .dma_burst_size = 64,
        .num_fbs = 2,
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .disp_gpio_num = -1,
        .pclk_gpio_num = 3,
        .vsync_gpio_num = 41,
        .hsync_gpio_num = 40,
        .de_gpio_num = 2,
        .data_gpio_nums = {8, 7, 6, 5, 4, 14, 13, 12, 11, 10, 9, 19, 18, 17, 16, 15},
        .timings = {
            .pclk_hz = LCD_PCLK_HZ,
            .h_res = DISPLAY_W,
            .v_res = DISPLAY_H,
            .hsync_back_porch = 8,
            .hsync_front_porch = 8,
            .hsync_pulse_width = 4,
            .vsync_back_porch = 16,
            .vsync_front_porch = 16,
            .vsync_pulse_width = 4,
            .flags = {
                .pclk_active_neg = true,
                .pclk_idle_high = true,
            },
        },
        .flags.fb_in_psram = true,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&cfg, &s_panel), TAG, "new rgb panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset");
    return esp_lcd_panel_init(s_panel);
}

static esp_err_t lvgl_init(void)
{
    const lvgl_port_cfg_t port_cfg = {
        .task_priority = configMAX_PRIORITIES - 4,
        .task_stack = 16384,
        .task_affinity = -1,
        .task_max_sleep_ms = 10,
        .timer_period_ms = 5,
    };
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "lvgl port init");

    const lvgl_port_display_cfg_t disp_cfg = {
        .panel_handle = s_panel,
        .control_handle = s_panel,
        .buffer_size = DISPLAY_W * DISPLAY_H,
        .double_buffer = false,
        .hres = DISPLAY_W,
        .vres = DISPLAY_H,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_spiram = true,
            .swap_bytes = DISPLAY_SWAP_BYTES,
            .direct_mode = true,
        },
    };
    const lvgl_port_display_rgb_cfg_t rgb_cfg = {
        .flags.avoid_tearing = true,
    };
    s_disp = lvgl_port_add_disp_rgb(&disp_cfg, &rgb_cfg);
    return s_disp ? ESP_OK : ESP_FAIL;
}

// GT911 capacitive touch on the shared I2C bus. It answers at 0x5D or 0x14 depending on the
// INT line level at reset, so try both.
static esp_err_t touch_init(void)
{
    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS,
        .control_phase_bytes = 1,
        .lcd_cmd_bits = 16,
        .flags.disable_control_phase = 1,
        .scl_speed_hz = 400000,
    };
    esp_lcd_touch_config_t tp_cfg = {
        .x_max = DISPLAY_W,
        .y_max = DISPLAY_H,
        .rst_gpio_num = TOUCH_GPIO_RST,
        .int_gpio_num = TOUCH_GPIO_INT,
    };
    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_touch_handle_t tp = NULL;
    esp_err_t err = ESP_FAIL;
    const uint16_t addrs[] = {ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP};
    for (int i = 0; i < 2 && err != ESP_OK; i++) {
        io_cfg.dev_addr = addrs[i];
        tp_cfg.driver_data = &io_cfg.dev_addr;
        if (esp_lcd_new_panel_io_i2c(board_i2c_bus(), &io_cfg, &io) == ESP_OK) {
            err = esp_lcd_touch_new_i2c_gt911(io, &tp_cfg, &tp);
            if (err != ESP_OK) {
                esp_lcd_panel_io_del(io);
            }
        }
    }
    ESP_RETURN_ON_ERROR(err, TAG, "GT911 not found");

    const lvgl_port_touch_cfg_t touch_cfg = {.disp = s_disp, .handle = tp};
    ESP_RETURN_ON_FALSE(lvgl_port_add_touch(&touch_cfg), ESP_FAIL, TAG, "lvgl touch");
    ESP_LOGI(TAG, "touch ready (GT911 at 0x%02X)", io_cfg.dev_addr);
    return ESP_OK;
}

esp_err_t display_init(void)
{
    ESP_RETURN_ON_ERROR(board_i2c_init(), TAG, "i2c");
    vTaskDelay(pdMS_TO_TICKS(200));   // let the STC8 helper MCU come up before talking to it
    ESP_RETURN_ON_ERROR(panel_init(), TAG, "panel");
    ESP_RETURN_ON_ERROR(lvgl_init(), TAG, "lvgl");
    if (touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "touch unavailable; carrying on without it");
    }
    ESP_LOGI(TAG, "display ready (%dx%d, swap_bytes=%d)", DISPLAY_W, DISPLAY_H, DISPLAY_SWAP_BYTES);
    return ESP_OK;
}

esp_err_t display_set_backlight(uint8_t percent)
{
    return board_backlight(percent);
}
