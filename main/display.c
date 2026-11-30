// Display bring-up for the Elecrow CrowPanel Advanced ESP32-P4 boards:
//  - 5": 800x480 RGB parallel panel; backlight via the on-board STC8 helper MCU (board.c).
//  - 7" / 10.1": 1024x600 MIPI-DSI panel with an EK79007 controller; backlight is PWM on a GPIO.
// Panel timings and pins match the boards' published examples. Both use a GT911 touch controller.

#include "display.h"

#include "board.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_panel_rgb.h"
#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
#include "esp_lcd_ek79007.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_ldo_regulator.h"
#endif
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "display";

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_panel_io;   // DSI command channel (7"/10.1" only)
static lv_display_t *s_disp;

#if !CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
// ---- 5": RGB parallel ----

// The board wires DATA0-4 to blue and DATA11-15 to red, which is LVGL's native RGB565 order,
// so no byte swap is needed (confirmed with colour bars).
#define DISPLAY_SWAP_BYTES 0

#define LCD_PCLK_HZ (18 * 1000 * 1000)

#define TOUCH_GPIO_RST 36
#define TOUCH_GPIO_INT 42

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
            .h_res = PANEL_W,
            .v_res = PANEL_H,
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

static esp_err_t add_display(void)
{
    const lvgl_port_display_cfg_t disp_cfg = {
        .panel_handle = s_panel,
        .control_handle = s_panel,
        .buffer_size = PANEL_W * PANEL_H,
        .double_buffer = false,
        .hres = PANEL_W,
        .vres = PANEL_H,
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

#else
// ---- 7" / 10.1": MIPI-DSI, EK79007 ----

// Elecrow's examples for these boards swap bytes for this panel. If the start-up colour bars
// come out wrong (red and blue garbled), flip this.
#define DISPLAY_SWAP_BYTES 1

#define TOUCH_GPIO_RST 40
#define TOUCH_GPIO_INT 42
#define DSI_LANES      2
#define DSI_LANE_MBPS  900
#define DPI_CLOCK_MHZ  51

static esp_err_t panel_init(void)
{
    // The DSI PHY runs from on-chip LDO3 at 2.5 V; LDO4 (3.3 V) feeds the panel side.
    static esp_ldo_channel_handle_t ldo3, ldo4;
    const esp_ldo_channel_config_t ldo3_cfg = {.chan_id = 3, .voltage_mv = 2500};
    const esp_ldo_channel_config_t ldo4_cfg = {.chan_id = 4, .voltage_mv = 3300};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo3_cfg, &ldo3), TAG, "LDO3");
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo4_cfg, &ldo4), TAG, "LDO4");

    esp_lcd_dsi_bus_handle_t bus;
    const esp_lcd_dsi_bus_config_t bus_cfg = {
        .bus_id = 0,
        .num_data_lanes = DSI_LANES,
        .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = DSI_LANE_MBPS,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &bus), TAG, "DSI bus");

    const esp_lcd_dbi_io_config_t io_cfg = {
        .virtual_channel = 0,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &io_cfg, &s_panel_io), TAG, "DBI io");

    const esp_lcd_dpi_panel_config_t dpi_cfg = {
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = DPI_CLOCK_MHZ,
        .virtual_channel = 0,
        .pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565,
        .num_fbs = 1,
        .video_timing = {
            .h_size = PANEL_W,
            .v_size = PANEL_H,
            .hsync_back_porch = 160,
            .hsync_pulse_width = 70,
            .hsync_front_porch = 160,
            .vsync_back_porch = 23,
            .vsync_pulse_width = 10,
            .vsync_front_porch = 12,
        },
    };
    ek79007_vendor_config_t vendor = {
        .mipi_config = {
            .dsi_bus = bus,
            .dpi_config = &dpi_cfg,
        },
    };
    const esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(s_panel_io, &dev_cfg, &s_panel), TAG, "EK79007");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset");
    return esp_lcd_panel_init(s_panel);
}

// Partial rendering into two full-size PSRAM buffers that are copied to the panel's frame
// buffer, as in the board's examples (the byte swap rules out drawing straight into it).
static esp_err_t add_display(void)
{
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = s_panel_io,
        .panel_handle = s_panel,
        .control_handle = s_panel,
        .buffer_size = PANEL_W * PANEL_H,
        .double_buffer = true,
        .hres = PANEL_W,
        .vres = PANEL_H,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_spiram = true,
            .swap_bytes = DISPLAY_SWAP_BYTES,
        },
    };
    const lvgl_port_display_dsi_cfg_t dsi_cfg = {0};
    s_disp = lvgl_port_add_disp_dsi(&disp_cfg, &dsi_cfg);
    return s_disp ? ESP_OK : ESP_FAIL;
}
#endif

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
    return add_display();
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
        .x_max = PANEL_W,
        .y_max = PANEL_H,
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
    vTaskDelay(pdMS_TO_TICKS(200));   // let the STC8 helper MCU (5") come up before talking to it
    ESP_RETURN_ON_ERROR(panel_init(), TAG, "panel");
    ESP_RETURN_ON_ERROR(lvgl_init(), TAG, "lvgl");
    if (touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "touch unavailable; carrying on without it");
    }
    ESP_LOGI(TAG, "%s display ready (%dx%d, swap_bytes=%d)", BOARD_NAME, PANEL_W, PANEL_H, DISPLAY_SWAP_BYTES);
    return ESP_OK;
}

esp_err_t display_set_backlight(uint8_t percent)
{
    return board_backlight(percent);
}

void display_frame(lv_obj_t *scr)
{
    lv_obj_set_style_pad_left(scr, DISPLAY_X0, 0);
    lv_obj_set_style_pad_right(scr, PANEL_W - DISPLAY_W - DISPLAY_X0, 0);
    lv_obj_set_style_pad_top(scr, DISPLAY_Y0, 0);
    lv_obj_set_style_pad_bottom(scr, PANEL_H - DISPLAY_H - DISPLAY_Y0, 0);
}
