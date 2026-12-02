#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"
#include "sdkconfig.h"

// The UI fills the panel: 800x480 on the 5" board, 1024x600 on the 7"/10.1". Layouts were
// drawn for 800x480; UI_SX()/UI_SY() spread a 5" position over a bigger panel (identity on the 5").
#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
#define PANEL_W 1024
#define PANEL_H 600
#define BOARD_NAME "CrowPanel Advanced 7\"/10.1\""
#else
#define PANEL_W 800
#define PANEL_H 480
#define BOARD_NAME "CrowPanel Advanced 5\""
#endif
#define DISPLAY_W PANEL_W
#define DISPLAY_H PANEL_H
#define UI_SX(x) ((x) * DISPLAY_W / 800)
#define UI_SY(y) ((y) * DISPLAY_H / 480)

// Where the UI starts on the panel (kept for code that converts touch points).
#define DISPLAY_X0 0
#define DISPLAY_Y0 0

// Brings up the panel, touch and LVGL for the board this was built for. Call once at start-up.
esp_err_t display_init(void);

// 0-100 %
esp_err_t display_set_backlight(uint8_t percent);

// Makes a screen (or layer) lay its children out in the 800x480 UI area. Children positioned
// with lv_obj_set_pos/align land inside it; touch points from lv_indev_get_point are panel
// coordinates, so subtract DISPLAY_X0/Y0 from them.
void display_frame(lv_obj_t *scr);

// Touch health: when the touch controller last answered (esp_timer µs) and how many times its
// I2C bus has been reset. False if there is no touch controller.
bool display_touch_status(int64_t *ok_us, uint32_t *resets);
