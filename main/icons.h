#pragma once
#include "lvgl.h"

// 8-bit alpha icons; tint with lv_obj_set_style_image_recolor().
extern const lv_image_dsc_t icon_cloud;       // time from NTP
extern const lv_image_dsc_t icon_satellite;   // time from GPS
extern const lv_image_dsc_t icon_sun;         // sunrise / sunset line
extern const lv_image_dsc_t icon_tiger;       // credits: KC9MNE
extern const lv_image_dsc_t icon_otter;       // credits: KO7TER

// Moon phases: index = round(age / synodic month * ICON_MOON_PHASES) % ICON_MOON_PHASES,
// 0 = new, 8 = full, waxing lit on the right.
#define ICON_MOON_PHASES 16
extern const lv_image_dsc_t *const icon_moon_phases[ICON_MOON_PHASES];
