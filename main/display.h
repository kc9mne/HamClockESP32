#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"
#include "sdkconfig.h"

// The UI is laid out for 800x480 (DISPLAY_W x DISPLAY_H). On the 5" board that is the whole
// panel; on the 7"/10.1" (1024x600) it is drawn centred, inside a border, until the layout
// learns to use the extra room. PANEL_W x PANEL_H is the physical panel.
#define DISPLAY_W 800
#define DISPLAY_H 480

#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
#define PANEL_W 1024
#define PANEL_H 600
#define BOARD_NAME "CrowPanel Advanced 7\"/10.1\""
#else
#define PANEL_W 800
#define PANEL_H 480
#define BOARD_NAME "CrowPanel Advanced 5\""
#endif

// Where the 800x480 UI starts on the panel.
#define DISPLAY_X0 ((PANEL_W - DISPLAY_W) / 2)
#define DISPLAY_Y0 ((PANEL_H - DISPLAY_H) / 2)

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
